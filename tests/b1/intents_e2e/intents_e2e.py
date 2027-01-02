"""What the apps ask through intents_module, in a whole Basecamp with its window: who may ask, what the
person is shown, and what their answer does. Run by nix/intents-e2e-test.nix, and on Windows by
tests/windows/run-basecamp-win-apps.ps1.

    python3 -I intents_e2e.py <Basecamp package> <catalog directory> <work directory>

The person is a keyboard: a sheet takes only that. On Linux it is an X server's, and Xvfb, openbox, xdotool and xwd have to be on
PATH, and stalonetray, xmessage and xprop; there the person has a mouse as well, for the buttons of the managers' pages. On Windows it is the computer's own, so
somebody has to be logged in with the screen unlocked, and leave it alone. There the package is used where it is, as the installer put it.
Every step is tried, also after one that failed; the exit code is 1 when any did."""

import contextlib
import gzip
import itertools
import json
import os
import queue
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import traceback
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

WINDOWS = os.name == "nt"
PACKAGE, CATALOG, WORK = (os.path.abspath(a) for a in sys.argv[1:4])
APP, SESS, USER = (os.path.join(WORK, d) for d in ("app", "sess", "user"))
if WINDOWS:
    APP = PACKAGE
EXE = ".exe" if WINDOWS else ""
CONFIG = os.path.join(SESS, "daemon-config.cbor")
STORE = SESS + "/state/local-store/"
# Form B: every view in the shell's own process.
FORM_B = WINDOWS or not os.path.exists(PACKAGE + "/bin/lcn-qt-view-host")

APPS, PACKAGES, PROBE = "app_manager_ui_backend", "package_manager_ui_backend", "intents_probe_backend"
SHIPPED = "openmetrics-ui"           # an app as its repository builds it
SHIPPED_VIEW = "openmetrics_ui_view"
PROBE_APP = "intents-probe-app"      # the test's own, in two versions with different contracts
PROBE_VIEW = "intents_probe_view"
PROBE_BLUE = "1f77b4"                # what it shows
CLOSED = "Logos Basecamp's window is closed"   # what an app hears that asks while nobody can be told
FIRST_X = os.path.join(USER, "window.ini")    # that the sheet of the first X was there
ICONS = 1240, 780                    # where a panel has the programs' icons
WAITS_RED = "e53e3e"                 # the dot on Basecamp's icon
LINUX_ONLY = "linux-only-app"        # in the catalogue for Windows
# The window's list of what runs is looked at every 2 s, and it takes three reloads: a start may be slower.
HELD_BACK_S = 9.0
# Without the shell's events a request is seen only by a look every 15 s.
SOON_S = 3.0
# The shell gives a view 30 s to come, counted from the app's start.
VIEW_TIMEOUT_S = 30.0

env = {k: v for k, v in os.environ.items()
       if k not in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORMTHEME", "LCN_QT_QML_DIR", "LCN_QT_PLUGINS_DIR", "WAYLAND_DISPLAY")}
env.update(HOME=os.path.join(WORK, "home"), LOGOS_NO_SCHEME_REGISTER="1", QML_IMPORT_PATH="", QML2_IMPORT_PATH="",
           QT_FORCE_STDERR_LOGGING="1")   # else Qt writes to the journal where there is one, and nowhere here
if not WINDOWS:
    env["QT_QPA_PLATFORM"] = "xcb"
results = []
left_out = []   # the steps that are not for this system or this form of Basecamp, each with the reason
why_not = []    # the reasons of the blocks that one is in


# ── CBOR, as much as the daemon's configuration has ─────────────────────────

def decode(b, p=0):
    major, a = b[p] >> 5, b[p] & 31
    p += 1
    if major == 7:
        return {20: False, 21: True, 22: None}[a], p
    if a >= 24:
        n = 1 << (a - 24)
        a, p = int.from_bytes(b[p:p + n], "big"), p + n
    if major == 0:
        return a, p
    if major == 1:
        return -1 - a, p
    if major == 2:
        return b[p:p + a], p + a
    if major == 3:
        return b[p:p + a].decode(), p + a
    out = []
    for _ in range(a * (2 if major == 5 else 1)):
        v, p = decode(b, p)
        out.append(v)
    return (dict(zip(out[::2], out[1::2])) if major == 5 else out), p


def encode(v):
    def head(major, n):
        if n < 24:
            return bytes([major << 5 | n])
        size = next(i for i in range(4) if n < 1 << (8 << i))
        return bytes([major << 5 | 24 + size]) + n.to_bytes(1 << size, "big")
    if v is None or isinstance(v, bool):
        return bytes([{False: 0xf4, True: 0xf5, None: 0xf6}[v]])
    if isinstance(v, int):
        return head(0, v) if v >= 0 else head(1, -1 - v)
    if isinstance(v, bytes):
        return head(2, len(v)) + v
    if isinstance(v, str):
        return head(3, len(v.encode())) + v.encode()
    if isinstance(v, list):
        return head(4, len(v)) + b"".join(map(encode, v))
    items = sorted((encode(k), encode(x)) for k, x in v.items())
    return head(5, len(v)) + b"".join(k + x for k, x in sorted(items, key=lambda i: (len(i[0]), i[0])))


# ── the command line, and what it is asked for ──────────────────────────────

def run(*args, **kw):
    return subprocess.run(args, env=env, stdin=subprocess.DEVNULL, text=True, encoding="utf-8", errors="replace",
                          timeout=kw.pop("timeout", 90), **kw)


def ctl(*args, timeout=60):
    """(exit code, the answer, its text)"""
    r = run(APP + "/bin/logosctl" + EXE, "--session-dir", SESS, "--json", "--timeout", f"{timeout}s", *args,
            capture_output=True, timeout=timeout + 30)
    text = (r.stdout + r.stderr).strip()
    try:
        return r.returncode, json.loads(r.stdout).get("result", {}), text
    except ValueError:
        return r.returncode, {}, text


def must(*args, **kw):
    rc, result, text = ctl(*args, **kw)
    assert rc == 0, f"logosctl {' '.join(args[:4])}: exit {rc}: {text[:600]}"
    return result


def call(module, method, request=None, instance=None):
    return must("call", module, method, "--instance", instance or module, "--request", json.dumps(request or {}))


def until(seconds, what, look, every=0.1):
    """What `look` gives once it gives something."""
    end = time.monotonic() + seconds
    while True:
        got = look()
        if got:
            return got
        assert time.monotonic() < end, f"not in {seconds:g} s: {what() if callable(what) else what}"
        time.sleep(every)


def modules():
    return {m["instance"]: m for m in must("module", "ls")["modules"]}


def runs(module):
    return any(m["module"] == module and m["state"] == "ready" for m in modules().values())


def starts_again(module, *which):
    """By command, after a stop. A stop answers while the module is still `stopping`, and core refuses a start before that is over.
    `must` fails for a start that a later stop ended [G1500]."""
    until(20, module + " has ended", lambda: all(m["state"] != "stopping" for m in modules().values() if m["module"] == module))
    answer = must("module", "start", module, *which)
    until(30, lambda: f"{module} runs again; the start answered {answer}, and now: {[m for m in modules().values() if m['module'] == module]}",
          lambda: runs(module), every=0.2)


def program_of(pid):
    """The name of the program that a process runs, without .exe."""
    if WINDOWS:
        file = run("powershell", "-NoProfile", "-Command", f"(Get-Process -Id {int(pid)}).Path", capture_output=True).stdout.strip()
        return file.rsplit("\\", 1)[-1].removesuffix(".exe")
    return os.path.basename(file_of(pid))


def file_of(pid):
    """The program's file that a process runs on Linux, and nothing once it has ended: that can be at any moment."""
    try:
        return os.readlink(f"/proc/{pid}/exe")
    except OSError:
        return ""


def pids_of(name):
    """The process ids of the package's programs of this name."""
    if WINDOWS:
        found = run("powershell", "-NoProfile", "-Command",
                    f"Get-Process {name} -ErrorAction SilentlyContinue | Where-Object {{ $_.Path -like '{APP}\\*' }} | ForEach-Object Id", capture_output=True)
        return [int(p) for p in found.stdout.split()]
    return [int(p) for p in os.listdir("/proc") if p.isdigit() and file_of(p) == f"{APP}/bin/{name}"]


def kill(pid):
    if WINDOWS:
        run("taskkill", "/F", "/PID", str(pid), capture_output=True, check=True)
    else:
        os.kill(pid, signal.SIGKILL)


def view_processes():
    """Where each view has a process of its own."""
    return {h["pid"] for h in must("host-stats")["hosts"] if program_of(h["pid"]) == "lcn-qt-view-host"}


def snapshot(manager):
    return call(manager, "apps_snapshot" if manager == APPS else "packages_snapshot", {"offset": 0, "limit": 100})


def row(manager, name):
    """The package's row in a manager's list."""
    return next((r for r in snapshot(manager)["rows"] if r.get("name") == name), None)


def has_the_catalog(manager):
    def said():
        got = snapshot(manager)
        return f"the catalog in {manager}: {[r.get('name') for r in got.pop('rows')]} {got}"
    until(30, said, lambda: row(manager, SHIPPED) and row(manager, PROBE_APP), every=0.5)


def link(url):
    root = open(APP + "/share/logos-basecamp/contracts/basecamp_shell_link.root").read().strip()

    def opened():
        rc, result, _ = ctl("call", "basecamp_shell", "open_link", "--instance", "shell", "--contract", root, "url=" + url)
        return rc == 0 and result.get("accepted")
    until(30, "the shell takes " + url, opened, every=1)


def open_managers():
    for ui in ("app_manager_ui", "package_manager_ui"):
        link("basecamp://app/" + ui)
        until(30, ui + " runs", lambda: runs(ui + "_backend") and runs(ui + "_view"), every=0.5)


# ── the person ──────────────────────────────────────────────────────────────

RESTART = "Restart Window"   # Form B's notice about an app that the running window cannot take
MAIN_WINDOW = "Logos Basecamp"


class OnXServer:
    """A screen, a window manager and a keyboard of the test's own."""

    def __init__(self):
        read, write = os.pipe()
        self.screen = subprocess.Popen(["Xvfb", "-displayfd", str(write), "-screen", "0", "1280x820x24", "-extension", "GLX",
                                        "-nolisten", "tcp"], pass_fds=[write], stderr=open(WORK + "/xvfb.log", "w"))
        os.close(write)
        env["DISPLAY"] = ":" + os.read(read, 16).decode().strip()
        self.windows = subprocess.Popen(["openbox"], env=env, stderr=open(WORK + "/openbox.log", "w"))

    def end(self):
        for p in (self.windows, self.screen):
            p.send_signal(signal.SIGTERM)
            p.wait()

    def find(self, title):
        return run("xdotool", "search", "--onlyvisible", "--name", title, capture_output=True).stdout.split()

    def title(self, window):
        return run("xdotool", "getwindowname", window, capture_output=True).stdout.strip()

    def on_the_screen(self):
        """Every program's windows, with or without a title."""
        return set(run("xdotool", "search", "--onlyvisible", "--class", ".", capture_output=True).stdout.split())

    def place(self, window):
        got = dict(l.split("=") for l in run("xdotool", "getwindowgeometry", "--shell", window, capture_output=True, check=True).stdout.split())
        return [int(got[k]) for k in ("X", "Y", "WIDTH", "HEIGHT")]

    def middle(self, window):
        x, y, width, height = self.place(window)
        return x + width // 2, y + height // 2

    def minimise(self, window):
        run("xdotool", "windowminimize", "--sync", window, check=True)

    def close(self, window):   # as by the button in its title
        run("xdotool", "windowquit", window, check=True)

    def is_in_front(self, window):   # and gets the keys
        return run("xdotool", "getactivewindow", capture_output=True).stdout.strip() == window

    def to_front(self, window):
        run("xdotool", "windowactivate", "--sync", window, check=True)

    def is_asked_to_look_at(self, window):
        return "_NET_WM_STATE_DEMANDS_ATTENTION" in run("xprop", "-id", window, "_NET_WM_STATE", capture_output=True, check=True).stdout

    @contextlib.contextmanager
    def another_window(self):
        """What the person works in beside Basecamp."""
        program = subprocess.Popen(["xmessage", "-title", "another program", "hello"], env=env)
        try:
            yield until(10, "another program's window", lambda: self.find("^another program$"))[0]
        finally:
            program.terminate()
            program.wait()

    def press(self, window, keys):
        run("xdotool", "windowactivate", "--sync", window, check=True)
        run("xdotool", "key", "--delay", "80", *keys, check=True)

    def click(self, x, y, button=1, times=1):
        """`y` below zero: from the lower edge of Basecamp's window. That is higher once the window was hidden, and openbox has fitted it in."""
        if y < 0:
            _, top, _, height = self.place(main_window()[0])
            y += top + height
        run("xdotool", "mousemove", str(x), str(y), check=True)
        time.sleep(0.3)   # the page sees the pointer come before it is pressed
        run("xdotool", "click", "--repeat", str(times), "--delay", "80", str(button), check=True)

    @contextlib.contextmanager
    def place_for_icons(self):
        """A panel for the programs' icons, as most desktops have one. It gives the middle of the first icon that comes there."""
        x, y = ICONS
        panel = subprocess.Popen(["stalonetray", "--geometry", f"1x1+{x}+{y}", "--icon-size", "24", "--slot-size", "24", "--window-layer", "top"],
                                 env=env, stderr=open(WORK + "/icons.log", "w"))
        try:
            time.sleep(1)
            assert panel.poll() is None, open(WORK + "/icons.log").read()
            yield x + 12, y + 12
        finally:
            panel.terminate()
            panel.wait()

    def log_out(self, window):
        """A desktop's session ends its programs so."""
        run("pkill", "-TERM", "-f", "logosd --session-dir " + SESS + "( |$)", check=True)

    def shot(self):
        """Its bytes, where the first pixel is, a line's and a pixel's length in bytes, and how wide and high it is."""
        dump = subprocess.run(["xwd", "-silent", "-root"], env=env, capture_output=True, check=True).stdout
        head = struct.unpack(">25I", dump[:100])
        assert head[7] == 0 and head[11] in (24, 32), head   # the least byte first: blue, green, red
        return dump, head[0] + 12 * head[19], head[12], head[11] // 8, head[4], head[5]

    def page(self):
        """What the window shows right of its sidebar, as a grid of points."""
        dump, pixels, line, size, width, height = self.shot()
        return [dump[at:at + 3] for y in range(60, height - 20, 5) for x in range(100, width - 20, 5) for at in [pixels + y * line + size * x]]

    def look_for(self, colour, left, top):
        """The middle of what has this colour on the screen, right of `left` and below `top`; None without any."""
        dump, pixels, line, size, width, height = self.shot()
        want = bytes(reversed(bytes.fromhex(colour)))
        near = [(x, y) for y in range(top, height) for x in range(left, width)
                if all(abs(dump[pixels + y * line + size * x + i] - want[i]) < 12 for i in range(3))]
        if len(near) < 20:   # some letters have more
            return None
        xs, ys = zip(*near)
        return (min(xs) + max(xs)) // 2, (min(ys) + max(ys)) // 2

    def has_a_mark(self):
        """Whether an app in the sidebar has the dot that says it waits. The sidebar has the same colour elsewhere, but none so small and full."""
        dump, pixels, line, size, width, height = self.shot()
        want = bytes(reversed(bytes.fromhex(INSTALL)))
        near = {(x, y) for y in range(40, height) for x in range(4, 60)
                if all(abs(dump[pixels + y * line + size * x + i] - want[i]) < 12 for i in range(3))}
        square = [(x, y) for x in range(4) for y in range(4)]     # the dot is six pixels wide, and round
        around = [(x, y) for x in range(-4, 9) for y in (-4, 8)] + [(x, y) for x in (-4, 8) for y in range(-4, 9)]
        return any(all((x + a, y + b) in near for a, b in square) and not any((x + a, y + b) in near for a, b in around) for x, y in near)

    def picture(self, file):
        if shutil.which("import"):
            run("import", "-window", "root", file)


class OnWindows:
    """The desktop and the keyboard of whoever is logged in. It looks at the package's own windows and at no other one."""

    KEYS = {"space": 0x20, "Tab": 0x09, "Escape": 0x1B, "shift": 0x10, "ctrl": 0x11, "alt": 0x12, "w": 0x57, "F4": 0x73}

    def __init__(self):
        import ctypes
        import ctypes.wintypes as w
        self.c, self.u, self.k = ctypes, ctypes.WinDLL("user32", use_last_error=True), ctypes.WinDLL("kernel32", use_last_error=True)
        self.each = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
        for name, result, *args in (("GetWindowTextW", ctypes.c_int, w.HWND, w.LPWSTR, ctypes.c_int),
                                    ("IsWindowVisible", w.BOOL, w.HWND), ("SetForegroundWindow", w.BOOL, w.HWND),
                                    ("GetForegroundWindow", w.HWND), ("EnumWindows", w.BOOL, self.each, w.LPARAM),
                                    ("PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM),
                                    ("SendMessageTimeoutW", ctypes.c_ssize_t, w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, w.LPVOID),
                                    ("GetWindowThreadProcessId", w.DWORD, w.HWND, w.LPDWORD),
                                    ("CreateWindowExW", w.HWND, w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD, *[ctypes.c_int] * 4,
                                     w.HWND, w.HMENU, w.HINSTANCE, w.LPVOID),
                                    ("GetMessageW", ctypes.c_int, ctypes.POINTER(w.MSG), w.HWND, w.UINT, w.UINT),
                                    ("DispatchMessageW", ctypes.c_ssize_t, ctypes.POINTER(w.MSG)),
                                    ("ShowWindow", w.BOOL, w.HWND, ctypes.c_int), ("IsIconic", w.BOOL, w.HWND),
                                    ("SendInput", w.UINT, w.UINT, ctypes.c_void_p, ctypes.c_int)):
            f = getattr(self.u, name)
            f.restype, f.argtypes = result, list(args)
        for name, result, *args in (("OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD), ("CloseHandle", w.BOOL, w.HANDLE),
                                    ("QueryFullProcessImageNameW", w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, w.LPDWORD)):
            f = getattr(self.k, name)
            f.restype, f.argtypes = result, list(args)

        class Key(ctypes.Structure):
            _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD), ("time", w.DWORD), ("extra", ctypes.c_size_t)]

        class Input(ctypes.Structure):   # as long as with the mouse's part, which is the longest
            _fields_ = [("type", w.DWORD), ("key", Key), ("rest", ctypes.c_ubyte * 8)]
        self.Key, self.Input = Key, Input
        assert self.u.GetForegroundWindow(), "nobody is logged in, or the screen is locked"

    def end(self):
        pass

    def is_ours(self, window):
        pid, size, file = self.c.c_ulong(), self.c.c_ulong(1024), self.c.create_unicode_buffer(1024)
        self.u.GetWindowThreadProcessId(window, self.c.byref(pid))
        process = self.k.OpenProcess(0x1000, False, pid.value)   # PROCESS_QUERY_LIMITED_INFORMATION
        if not process:
            return False
        known = self.k.QueryFullProcessImageNameW(process, 0, file, self.c.byref(size))
        self.k.CloseHandle(process)
        return bool(known) and file.value.lower().startswith(PACKAGE.lower() + "\\")

    def find(self, title):
        found = []

        def look(window, _):
            if self.u.IsWindowVisible(window) and self.is_ours(window) and re.search(title, self.title(window)):
                found.append(window)
            return True
        self.u.EnumWindows(self.each(look), 0)
        return found

    def title(self, window):
        text = self.c.create_unicode_buffer(512)
        self.u.GetWindowTextW(window, text, 512)
        return text.value

    def close(self, window):
        assert self.u.PostMessageW(window, 0x0010, 0, 0)   # WM_CLOSE

    def log_out(self, window):
        """What Windows says to a window when somebody logs off or shuts the computer down. It would end the programs then: here they end
        by themselves or not at all."""
        for message, yes in (0x0011, 0), (0x0016, 1):   # WM_QUERYENDSESSION, WM_ENDSESSION
            assert self.u.SendMessageTimeoutW(window, message, yes, 0x80000000, 2, 5000, None), "the window does not answer"

    def key(self, name, up):
        one = self.Input(type=1, key=self.Key(vk=self.KEYS[name], flags=2 if up else 0))
        assert self.u.SendInput(1, self.c.byref(one), self.c.sizeof(one)) == 1, "Windows takes no keys"

    def is_in_front(self, window):
        return self.u.GetForegroundWindow() == window

    def to_front(self, window):
        for _ in range(20):
            if self.is_in_front(window):
                break
            self.key("alt", False)   # Windows lets only the program that had the last key put a window in front
            self.u.SetForegroundWindow(window)
            self.key("alt", True)
            time.sleep(0.1)

    @contextlib.contextmanager
    def another_window(self):
        """A window of this program's own, which works on while the test goes on: what the person has in front."""
        made, w = queue.SimpleQueue(), self.c.wintypes

        def lives():
            made.put(self.u.CreateWindowExW(0, "STATIC", "another program", 0x10CF0000, 80, 80, 700, 400, None, None, None, None))
            message = w.MSG()
            while self.u.GetMessageW(self.c.byref(message), None, 0, 0) > 0:
                self.u.DispatchMessageW(self.c.byref(message))
        threading.Thread(target=lives, daemon=True).start()
        window = made.get()
        assert window, "Windows makes no window"
        try:
            yield window
        finally:
            self.u.ShowWindow(window, 0)   # it goes with the program

    def minimise(self, window):
        self.u.ShowWindow(window, 6)

    def goes(self, pid, on):
        process = self.k.OpenProcess(0x0800, False, pid)   # PROCESS_SUSPEND_RESUME
        assert process, "Windows does not open the process"
        call = self.c.WinDLL("ntdll")["NtResumeProcess" if on else "NtSuspendProcess"]
        assert call(self.c.wintypes.HANDLE(process)) == 0
        self.k.CloseHandle(process)

    def press(self, window, keys):
        self.to_front(window)
        for key in keys:
            # Before each one: a key must never go to another window.
            assert self.u.GetForegroundWindow() == window, f"{self.title(window)!r} is not in front"
            parts = key.split("+")
            for part in parts:
                self.key(part, False)
            for part in reversed(parts):
                self.key(part, True)
            time.sleep(0.08)

    def picture(self, file):
        """Each window by itself, as it draws itself: nothing else of the desktop is in it."""
        windows = ", ".join(str(int(w)) for w in self.find("."))
        if not windows:
            return
        script = """
            Add-Type -AssemblyName System.Drawing
            Add-Type -Namespace Test -Name Window -MemberDefinition '
              public struct Rect { public int Left, Top, Right, Bottom; }
              [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
              [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out Rect r);
              [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w, IntPtr dc, uint flags);'
            [void][Test.Window]::SetProcessDPIAware()
            $n = 0
            foreach ($w in WINDOWS) {
              $r = New-Object Test.Window+Rect
              if (-not [Test.Window]::GetWindowRect([IntPtr]$w, [ref]$r) -or $r.Right -le $r.Left -or $r.Bottom -le $r.Top) { continue }
              $p = New-Object Drawing.Bitmap ($r.Right - $r.Left), ($r.Bottom - $r.Top)
              $g = [Drawing.Graphics]::FromImage($p); $dc = $g.GetHdc()
              [void][Test.Window]::PrintWindow([IntPtr]$w, $dc, 2)
              $g.ReleaseHdc($dc); $p.Save('FILE' + $n + '.png'); $n++
            }""".replace("WINDOWS", windows).replace("FILE", file.removesuffix(".png") + "-")
        run("powershell", "-NoProfile", "-Command", script, capture_output=True)


person = None


def sheets(word):
    """The shell's sheets on the screen that ask about `word` ("Install", "Uninstall", RESTART, ...)."""
    return person.find(f"Basecamp .* {word}" + ("" if word == RESTART else " Package"))


def answer(word, what):
    window = until(20, f"the sheet to {word.lower()}", lambda: sheets(word))[-1]
    keys = {"no": ["space"],                                     # Cancel has the focus, or "Not now"
            "yes": ["Tab", "space"] if word in ("Install", "Set Up", RESTART) else ["shift+Tab", "space"]}
    if what == "closed":
        person.close(window)
    elif what == "no":
        person.press(window, keys[what])
    else:
        time.sleep(1)   # a sheet takes no yes in its first half second
        for now in keys[what], keys[what][-1:], keys[what][-1:]:   # on a slow machine that was still too early, and nothing has happened
            person.press(window, now)
            for _ in range(20):
                if window not in sheets(word):
                    return
                time.sleep(0.1)
    until(10, f"the sheet to {word.lower()} goes after \"{what}\"", lambda: window not in sheets(word))


def soon(what, start):
    took = time.monotonic() - start
    print(f"   {what} came after {took:.2f} s")
    assert took < SOON_S, "seen only by the slow look"


def shown(word, what, start):
    until(20, what, lambda: sheets(word), every=0.05)
    soon(what, start)


def ask(manager, method, name, word=None, within=30, **more):
    """A manager's request about a package, and its sheet, which has to come soon."""
    request = {"name" if manager == APPS else "package": name, **more}
    refused = []

    def asked():
        got = call(manager, method, request)
        if "failure" in got:
            refused[:] = [got["failure"]]
        return "handle" in got
    first = time.monotonic()
    until(within, lambda: f"{manager} may ask: {refused}", asked, every=1)
    start = time.monotonic()
    if refused:
        print(f"   refused for {start - first:.0f} s: {refused[0]}")
    if word:
        shown(word, f"the sheet of {method}", start)


def install(name, manager=PACKAGES, **more):
    """A person's install in a manager's screen, and their yes."""
    ask(manager, "request_install", name, "Install", **more)
    answer("Install", "yes")
    assert settled(manager, name)[0] == 2, row(manager, name)
    until(30, name + " is installed", lambda: row(manager, name)["installed"], every=0.5)


def uninstall(name, manager=PACKAGES):
    ask(manager, "request_uninstall", name, "Uninstall")
    answer("Uninstall", "yes")
    assert settled(manager, name)[0] == 2, row(manager, name)
    until(30, name + " is not installed", lambda: not row(manager, name)["installed"], every=0.5)


def open_app():
    """App Manager's "Open"; the time of it."""
    start = time.monotonic()
    got = call(APPS, "launch_app", {"name": SHIPPED})
    assert "handle" in got, got
    return start


def shipped_state():
    return next((m["state"] for m in modules().values() if m["module"] == SHIPPED_VIEW), None)


def settled(manager, name):
    """How the manager's request about `name` ended: 2 approved, 3 denied, 4 cancelled, 5 failed, 7 not known."""
    r = until(40, lambda: f"an outcome for {name}: {row(manager, name)}",
              lambda: (r := row(manager, name)) and r["request_state"] > 1 and r, every=0.5)
    return r["request_state"], r["request_message"]


# ── the managers' pages, as a person uses them: with the mouse, by what they show ──

INSTALL, UNINSTALL = "ed7b58", "fb3748"   # the design system's `primary`, a button's, and `error`, the words "Uninstall"
WORKSPACE, SETTINGS = (48, 125), (48, -87)   # the sidebar's first button and its last one. Its lower part goes with the window's lower edge.
APP_MANAGER = (48, -187)
DASHBOARD, APPS_INSPECTOR, MODULE_INSPECTOR = (180, 198), (194, 238), (201, 278)   # the first of the settings' sections
DETAILS = 834, 600                        # where the details have their buttons: right of the list, and at the bottom
PACKAGE_UNINSTALL = 1183, 745             # Package Manager's, which has no colour of its own


def tile(name):
    """Where the app's tile is on the page: the first section's are in one line, by name."""
    apps = [r["name"] for r in snapshot(APPS)["rows"] if not r["section_header"]]
    assert apps.index(name) < 4, apps
    return 465 + 216 * apps.index(name), 300


def line(name):
    """Where the package's line is in Package Manager's table, by the Install buttons: every line has one now. A notice moves them down."""
    packages = [r["name"] for r in snapshot(PACKAGES)["rows"] if not r.get("section_header")]
    middle = until(10, "the Install buttons", lambda: person.look_for(INSTALL, 1000, 290), every=0.5)[1]
    return 500, middle + 64 * packages.index(name) - 32 * (len(packages) - 1)


def show_apps():
    """App Manager's page, in front and as somebody finds it who comes to it: without an app's details."""
    link("basecamp://app/package_manager_ui")
    until(10, "the details close with the page that has them", lambda: not call(APPS, "get_view_state")["selected_app_name"], every=0.2)
    link("basecamp://app/app_manager_ui")
    time.sleep(1)


def press_in_the_details(colour, what):
    person.click(*until(15, f"\"{what}\" in the app's details", lambda: person.look_for(colour, *DETAILS), every=0.5))


def answered(word, name, there):
    """The sheet that the page asked for, the person's yes, and what it does."""
    shown(word, "the sheet", time.monotonic())
    answer(word, "yes")
    until(30, f"{name} is {'' if there else 'not '}installed", lambda: row(APPS, name)["installed"] == there, every=0.5)


# ── Form B: an installed app in the shell's own process ─────────────────────

@contextlib.contextmanager
def all_places_taken(while_s=0.5, free_s=0.25):
    """The four connections that logosd serves at a time on logosctl's socket are somebody else's, again and again for a moment."""
    over = threading.Event()

    def take():
        while not over.is_set():
            held = [socket.socket(socket.AF_UNIX) for _ in range(4)]
            for s in held:
                s.connect(SESS + "/run/logosctl.sock")
            over.wait(while_s)
            for s in held:
                s.close()
            over.wait(free_s)
    taker = threading.Thread(target=take)
    taker.start()
    try:
        yield
    finally:
        over.set()
        taker.join()


class Admissions:
    """Stands on logosctl's socket before the daemon, and keeps each admission that the shell asks for. `spoil`: the contents' root
    that is changed in the first of them on the way. `older`: every answer says that the window has to restart for it."""

    # {"restart_required": false}, and with true
    TAKEN = b"\x70restart_required\xf4", b"\x70restart_required\xf5"

    def __init__(self, spoil=None, older=False):
        self.seen, self.spoil, self.older = [], spoil, older
        self.path = SESS + "/run/logosctl.sock"
        os.rename(self.path, self.path + ".daemon")
        self.server = socket.socket(socket.AF_UNIX)
        self.server.bind(self.path)
        os.chmod(self.path, 0o600)
        self.server.listen(16)
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            try:
                shell, _ = self.server.accept()
            except OSError:
                return
            daemon = socket.socket(socket.AF_UNIX)
            daemon.connect(self.path + ".daemon")
            for a, b, look in ((shell, daemon, True), (daemon, shell, False)):
                threading.Thread(target=self.pass_on, args=(a, b, look), daemon=True).start()

    def pass_on(self, a, b, look):
        try:
            while head := a.recv(4, socket.MSG_WAITALL):
                body = a.recv(int.from_bytes(head, "big"), socket.MSG_WAITALL)
                if look and not self.lets_through(body):
                    continue
                if look and b"admit-group-member" in body:
                    self.seen.append(decode(body)[0]["command"])
                    if self.spoil:
                        body = body.replace(self.spoil, self.spoil[::-1])
                        self.spoil = None
                if self.older and not look:
                    body = body.replace(*self.TAKEN)
                b.sendall(head + body)
        except OSError:
            pass
        for s in (a, b):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def lets_through(self, question):
        return True

    def __enter__(self):
        return self

    def __exit__(self, *_):
        os.rename(self.path + ".daemon", self.path)
        time.sleep(0.2)
        self.server.close()


class DeafToAQuit(Admissions):
    """The same place, and the daemon never hears of a Quit."""

    def lets_through(self, question):
        return b"shutdown_runtime" not in question


class LateAndDeafToAQuit(DeafToAQuit):
    """The same place: the daemon hears nothing until it `hears`, and then everything but a Quit."""

    def __init__(self):
        self.hears = threading.Event()
        super().__init__()

    def lets_through(self, question):
        self.hears.wait(60)
        return super().lets_through(question)


def goes(pid, on):
    """A program goes on, or stands still: it is there, takes what it is sent, and does nothing with it."""
    if WINDOWS:
        person.goes(pid, on)
    else:
        os.kill(pid, signal.SIGCONT if on else signal.SIGSTOP)


@contextlib.contextmanager
def logosd_stands_still():
    pid, = pids_of("logosd")
    goes(pid, False)
    try:
        yield
    finally:
        goes(pid, True)


def window_group():
    return next(g for g in must("group", "ls")["groups"] if g["name"] == "ui")


def signer_and_root(app):
    record = next(p for p in must("package", "list")["packages"] if p["identity"]["package"] == app)
    return record["signer"]["public_key"], record["manifest_commitment"]["value_root"]


def admitted():
    return [(a["module"], a["signer"]) for a in window_group()["runtime_admissions"]]


def let_in_by_the_install():
    """The yes to the install was the consent: the app's view may share the window, and nothing was started."""
    signer, _ = signer_and_root(SHIPPED)
    assert signer == open(CATALOG + "/pubkey.hex").read().strip(), signer
    assert admitted() == [(SHIPPED_VIEW, signer)] and not runs(SHIPPED_VIEW), window_group()


def opens_by_itself(daemon):
    """An app without its admission, as an install leaves it that could not reach the daemon. Its opening asks for it by the
    installed signer and contents, and what the daemon refuses starts and restarts nothing. The time of the opening that went well."""
    signer, root = signer_and_root(SHIPPED)
    open_app()                              # for other contents than the installed ones: the daemon refuses
    until(10, "an admission", lambda: daemon.seen)
    time.sleep(2)
    assert admitted() == [] and not runs(SHIPPED_VIEW) and not sheets(RESTART), window_group()
    start = open_app()
    until(20, "the second admission", lambda: len(daemon.seen) == 2)
    for asked in daemon.seen:
        print("   asked of the daemon:", {k: v.hex() if isinstance(v, bytes) else v for k, v in asked.items()})
        assert (asked["module"], asked["signer"].hex(), asked["expected_manifest_root"].hex()) == (SHIPPED_VIEW, signer, root)
    return start


def opens_in_the_running_window():
    """An app that is new to the window opens in it [G1477]: no notice, the same program, and what is open stays open."""
    host, open_before = window_group()["host_pid"], {i for i, m in modules().items() if m["state"] == "ready"}
    signer, root = signer_and_root(SHIPPED)
    if WINDOWS:   # Python has no AF_UNIX there, so nobody can listen to what the daemon is asked
        start = open_app()
    else:
        must("group", "remove", "ui", SHIPPED_VIEW, "--signer", signer)
        assert admitted() == [], window_group()
        with Admissions(spoil=bytes.fromhex(root)) as daemon:
            start = opens_by_itself(daemon)
    until(20, SHIPPED_VIEW + " starts", lambda: shipped_state() != "unloaded", every=0.05)
    soon("the start", start)
    until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.2)
    ui = window_group()
    assert ui["host_pid"] == host and not sheets(RESTART), ui
    assert admitted() == [(SHIPPED_VIEW, signer)] and SHIPPED_VIEW in [m["module"] for m in ui["live_members"]], ui
    assert open_before <= {i for i, m in modules().items() if m["state"] == "ready"}, modules()


@contextlib.contextmanager
def nobody_helps():
    """logosd alone starts the window again [G1474]. A program of the package that starts it too can be too early: logosd then ends the
    new window for the old one, now and then. So here the package's own program only notes that it was asked for."""
    program, note = APP + "/bin/LogosBasecamp", os.path.join(WORK, "asked-for-help")
    os.rename(program, program + ".away")
    try:
        with open(program, "w", opener=lambda path, flags: os.open(path, flags, 0o755)) as f:
            f.write(f"#!/bin/sh\necho \"$@\" >> '{note}'\n")
        yield
        assert not os.path.exists(note), "the window asked another program to start it: " + open(note).read()
    finally:
        os.replace(program + ".away", program)


def opens_after_a_restart():
    """The notice, which comes when the running window cannot take an app: "Not now" leaves everything as it is, "Restart window" opens
    the app. A real window takes this one, so the daemon's answer is changed on its way, to what a logosd before G1478 said."""
    host, (signer, _) = window_group()["host_pid"], signer_and_root(PROBE_APP)

    def opened():
        must("group", "remove", "ui", PROBE_VIEW, "--signer", signer)   # else no admission is asked for
        start = time.monotonic()
        link("basecamp://app/" + PROBE_APP)
        shown(RESTART, "the notice", start)

    with Admissions(older=True), nobody_helps():
        opened()
        person.picture(os.path.join(WORK, "notice.png"))
        answer(RESTART, "no")
        time.sleep(1)
        assert window_group()["host_pid"] == host and runs(SHIPPED_VIEW) and not runs(PROBE_VIEW), window_group()

        again = "host-group: stop-group ui started shell again"
        before = shell_log().count(again)
        opened()
        answer(RESTART, "yes")
        until(60, "the app in the window that was started again",
              lambda: (g := window_group())["host_alive"] and g["host_pid"] != host and runs("basecamp_shell") and runs(PROBE_VIEW), every=0.3)
    until(20, "logosd says that it started the window", lambda: shell_log().count(again) == before + 1, every=0.3)
    ui = window_group()
    assert (PROBE_VIEW, signer) in admitted() and PROBE_VIEW in [m["module"] for m in ui["live_members"]] and not sheets(RESTART), ui
    shown_again = time.monotonic()
    until(30, "the window", lambda: person.find(MAIN_WINDOW))
    print(f"   its window is there {time.monotonic() - shown_again:.1f} s after the app runs")
    open_managers()   # the window that was started again has only the app open


def probe(method, intent="basecamp.apps.launch"):
    """What the installed app gets for its own call: (how far it came, the words)."""
    return probed(method, ask_as_probe(method, intent))


def ask_as_probe(method, intent="basecamp.apps.launch"):
    return call(PROBE, "ask", {"method": method, "intent": intent}, instance=probe_instance())["number"]


def probed(method, number):
    got = until(40, "the probe's answer", lambda: (a := call(PROBE, "answer", instance=probe_instance()))["done"]
                and a["number"] == number and a, every=0.3)
    print(f"   {method}: {got['stage']}: {got['text'][:160]}")
    return got["stage"], got["text"]


def file_dialogs():
    """The file dialogs that the probe's view has on the screen. Their title begins with the name of the view."""
    return person.find(PROBE_VIEW + ".* Open file")


def app_managers_page():
    """The line under "All", the first of its tabs, where the page is on the screen."""
    return person.look_for(INSTALL, 100, 150)


def secret_questions():
    """Basecamp's own window that asks for a secret on behalf of an app."""
    return person.find(MAIN_WINDOW + " .* Enter password")


def file_question():
    """The probe's view asks Basecamp for a file: once the dialog is there or the view has its answer, what `file_answer` takes."""
    def asked():   # a view that has just come may not hear its backend yet
        number = call(PROBE, "ask_for_file", instance=probe_instance())["number"]
        end = time.monotonic() + 8
        while time.monotonic() < end:
            if file_dialogs() or call(PROBE, "answer", instance=probe_instance())["done"]:
                return number
            time.sleep(0.2)
    return until(30, "the view asks for a file", asked)


def file_answer(number):
    got = until(10, "what the view got", lambda: (a := call(PROBE, "answer", instance=probe_instance()))["done"] and a, every=0.2)
    assert (got["number"], got["stage"]) == (number, "file"), got
    print("   the view got", got["text"])
    return got["text"]


def gets_a_file():
    """The probe's view is in front, so it may ask."""
    asked = file_question()
    dialogs = file_dialogs()
    assert dialogs, "no dialog for the app in front: " + file_answer(asked)
    person.close(dialogs[0])
    assert file_answer(asked) == "CANCELLED"


def no_file():
    """The probe's view is not in front, so it may not ask."""
    asked = file_question()
    dialogs = file_dialogs()
    for dialog in dialogs:
        person.close(dialog)
    assert (len(dialogs), file_answer(asked)) == (0, "NOT_ACTIVE"), "a file dialog of an app that is not in front"


def show_probe():
    """The probe's app in front, open."""
    call(APPS, "launch_app", {"name": PROBE_APP})
    until(60, PROBE_VIEW + " runs", lambda: runs(PROBE_VIEW) and runs(PROBE), every=0.3)
    time.sleep(1)


def came_not_back():
    """After a Quit with the probe's app open. What logosd starts again by itself is there before the managers' pages are."""
    left = {m["module"]: m["state"] for m in modules().values() if m["module"] in (PROBE, PROBE_VIEW)}
    assert left == {PROBE: "unloaded", PROBE_VIEW: "unloaded"}, f"an app that ended with Basecamp: {left}"


def probe_instance():
    return next(i for i, m in modules().items() if m["module"] == PROBE)


# ── steps ───────────────────────────────────────────────────────────────────

@contextlib.contextmanager
def only(here, why):
    """The steps of this block are for some systems or for one form of Basecamp. Elsewhere each says that it is left out, and why."""
    why_not.extend([] if here else [why])
    yield
    if not here:
        why_not.pop()


def step(name):
    def wrap(f):
        print(f"== {name}", flush=True)
        if why_not:
            left_out.append((name, why_not[0]))
            print(f"   left out: {why_not[0]}", flush=True)
            return
        start = time.monotonic()
        try:
            f()
            ok = True
        except (AssertionError, subprocess.SubprocessError, KeyError, StopIteration) as e:
            ok = False
            print(f"   {type(e).__name__}, line {[f.lineno for f in traceback.extract_tb(e.__traceback__) if f.name == '_'][-1]}: {e}")
            print("".join(f"   {l}\n" for l in shell_log().splitlines() if "ended unexpectedly" in l), end="")
            pictures(name)
            if all(before for _, before in results):   # the later ones may come from this one, and its session's log is not the last one's
                print_log("the log at the first step that failed")
        results.append((name, ok))
        if WINDOWS and ok:
            person.picture(os.path.join(WORK, f"step-{len(results):02}.png"))
        print(f"   {'ok' if ok else 'FAILED'} ({time.monotonic() - start:.1f} s)", flush=True)
    return wrap


def pictures(name):
    person.picture(os.path.join(WORK, f"failed-{len(results):02}.png"))
    print("   on the screen:", [person.title(w) for w in person.find(".")])


def prepare():
    """A session with a second intents_module: started first, and running before the shell's own one is. And with so many modules more, which
    nobody starts, that the Runtime's list has a second page, where the apps and most built-in parts are."""
    if not WINDOWS:
        shutil.copytree(PACKAGE, APP, symlinks=True)
        run("chmod", "-R", "u+w", APP, check=True)
    for d in (USER, env["HOME"]):
        os.makedirs(d, exist_ok=True)
    run(APP + "/bin/LogosBasecamp" + EXE, "--config-only", "--session-dir", SESS, "--user-dir", USER, "--node-mode", "managed",
        "--development-trust", check=True)
    config, _ = decode(open(CONFIG, "rb").read())
    for entries in [v for v in config.values() if isinstance(v, list)]:
        for e in [e for e in entries if isinstance(e, dict) and e.get("instance") == "intents"]:
            twin = dict(e, instance="intents_twin")
            if "state_assignment" in twin:
                twin["state_assignment"] = "intents_twin"
            entries.insert(entries.index(e) + 1, twin)   # the shell starts the first one of the list again
        for e in [e for e in entries if isinstance(e, dict) and e.get("instance") == "package_manager_ui_view"]:
            entries += [dict(e, instance=f"another_{i:02}") for i in range(97)]   # before the names of apps, `m-…`
    start = config["orchestration"]["start"]
    start.remove("intents")
    start.insert(0, "intents_twin")
    edited = os.path.join(WORK, "edited.cbor")
    open(edited, "wb").write(encode(config))
    shutil.rmtree(SESS)
    must("init", "--config", "@" + edited, "--development")
    for app in (APPS, PACKAGES):   # the command line presses what a person would in the managers' screens
        ui = app.removesuffix("_backend")
        must("policy", "add-rule", "--file", CONFIG, "--kind", "allow", "--subject-instance", "lcn_call",
             "--contract", f"@{APP}/share/logos-basecamp/builtins/{ui}/{ui}_view/backend.lcnbd",
             "--provider-module", app, "--action", "discover,establish-route,renew-route,call,subscribe-event")
    must("trust", "anchor", "add", "--kid", "intents-e2e-key", "--key", open(CATALOG + "/pubkey.hex").read().strip(),
         "--development", SHIPPED, PROBE_APP, *([LINUX_ONLY] if WINDOWS else []))
    os.makedirs(STORE, exist_ok=True)
    for name in os.listdir(CATALOG + "/objects"):
        shutil.copyfile(f"{CATALOG}/objects/{name}", STORE + name)
        os.chmod(STORE + name, 0o600)


def archive_of(view):
    """The stored package that holds `view`."""
    for name in os.listdir(STORE):
        data = open(STORE + name, "rb").read()
        if data[:2] == b"\x1f\x8b" and view.encode() + b"/" in gzip.decompress(data):
            return STORE + name
    raise AssertionError("no archive holds " + view)


def shell_log():
    return "".join(open(os.path.join(d, f), encoding="utf-8", errors="replace").read()
                   for d, _, files in os.walk(SESS + "/logs") for f in files)


def tabs():
    """The apps that got a tab since Basecamp's start: each begins a new log."""
    return re.findall(r'Added plugin dock to WorkspaceArea: .* \(module: "(.*?)"', shell_log())


def print_log(what):
    """Its end, without what the test itself asked while it waited, and without Qt's word about each picture."""
    dull = re.compile(r": exit 0|logosctl: (list_modules|host-stats) from .*: (OK|ok)$|QQuickRenderControl: No QRhi")
    print(f"--- {what} ---")
    for line in [x for x in shell_log().splitlines() if not dull.search(x)][-250:]:
        print(line[:400])


refused_timers = set()   # what the logs of all sessions say of them


def look_for_refused_timers():
    """A session's log goes when the next one starts."""
    refused_timers.update(line for line in shell_log().splitlines() if "Failed to create a precise timer" in line)


def files_below(folder, *names):
    """The files there whose path has one of `names` in it. At times Windows does not list a folder that
    changes just then ("WinError 0"): that is said, not passed over."""
    walk = os.walk(folder, onerror=lambda e: print("   not listed:", e, flush=True))
    return [f for d, _, files in walk for f in (os.path.join(d, name) for name in files)
            if any(name in f[len(folder):] for name in names)]


def basecamp():
    """Basecamp, as by a click on its icon."""
    look_for_refused_timers()
    run(APP + "/bin/LogosBasecamp" + EXE, "--session-dir", SESS, "--user-dir", USER, "--development-trust",
        "--timeout-ms", "60000", check=True, timeout=120)


def main_window():
    return person.find(MAIN_WINDOW + "$")


def shell_process():
    """The process that has Basecamp's window; None between the end of one and the start of the next."""
    if WINDOWS:   # host-stats does not name it there
        return next(iter(pids_of("lcn-qt-host")), None)
    return next((h["pid"] for h in must("host-stats")["hosts"] if program_of(h["pid"]) == "lcn-qt-host"), None)


def with_window():
    """Basecamp runs, also after a step that failed, and this is its window."""
    basecamp()
    return until(10, "the window", main_window)[0]


def first_x():
    """The sheet of the first X, which is once for each user folder and not on macOS."""
    if os.path.exists(FIRST_X):
        os.remove(FIRST_X)
    person.close(until(10, "the window", main_window)[0])
    sheet = until(10, "the sheet at the first X", lambda: person.find("Basecamp .* Close Window"))[0]
    assert main_window(), "the window is gone behind its sheet"
    return sheet


def close_the_window():
    """By the X in its title: the window goes, and nothing else does."""
    process = shell_process()
    if os.path.exists(FIRST_X):
        person.close(until(10, "the window", main_window)[0])
    else:
        person.press(first_x(), ["space"])   # "Close the window" has the focus
    until(10, "the window goes", lambda: not main_window())
    time.sleep(4)   # Basecamp ends in less
    assert shell_process() == process and runs("basecamp_shell"), modules()
    assert not main_window(), "the window came back by itself"


def has_ended(how):
    until(60, how + " ends Basecamp", lambda: ctl("status")[0] != 0, every=0.5)


def quit_failed():
    """Basecamp says that it could not quit: the window is there, and the sheet over it."""
    sheet = until(60, "Basecamp says that it could not quit", lambda: person.find("Basecamp .* Could Not Quit"), every=0.2)[0]
    assert main_window(), "the sheet stands alone on the screen"
    return sheet


@contextlib.contextmanager
def quit_failed_behind(silence, put_away, meanwhile=lambda: None):
    """The person has quit, put the window away and works in another program, and logosd did not answer. Their keys are still that program's,
    and on Linux nothing opens before they come. Its window, and whether that is on the screen."""
    window, words = main_window()[0], "did not end Basecamp at the Quit"
    before = shell_log().count(words)

    def seen():
        return [w for w in main_window() if not (WINDOWS and person.u.IsIconic(w))]
    with person.another_window() as other, silence:
        if WINDOWS:   # it has no key for it
            sheet = first_x()
            time.sleep(1)   # it takes no yes in its first half second
            person.press(sheet, ["shift+Tab", "space"])
        else:
            person.press(window, ["ctrl+q"])
        time.sleep(1)
        put_away(window)
        until(5, "the window goes", lambda: not seen())
        person.to_front(other)
        meanwhile()
        until(60, "the Quit fails", lambda: shell_log().count(words) > before)
        time.sleep(2)
        assert person.is_in_front(other), "Basecamp takes the keys"
        if not WINDOWS:
            assert not person.find("Basecamp .* Could Not Quit"), "a sheet while the person works elsewhere: on X it would have the keys"
            assert person.is_asked_to_look_at(window), "nothing asks the person to come"
        yield window, bool(seen())


def quit_fails_behind(silence, put_away, meanwhile=lambda: None):
    """The same, and then the person comes and reads what happened. Whether the window was on the screen before that, and the sheet."""
    with quit_failed_behind(silence, put_away, meanwhile) as (window, there):
        if not WINDOWS:
            person.to_front(window)
        sheet = quit_failed()
        if WINDOWS:
            person.to_front(sheet)
        until(5, "the sheet has the keys", lambda: person.is_in_front(sheet))
        time.sleep(1)
    return there, sheet


def keep_open(sheet):
    person.press(sheet, ["Escape"])
    until(5, "the sheet goes", lambda: not person.find("Basecamp .* Could Not Quit"))
    assert main_window(), "the window goes with the sheet"


def ended_in_order(start):
    """What this start finds of the logosd before it."""
    words = "the Runtime ended without completing shutdown"
    before = shell_log().count(words)
    start()
    assert shell_log().count(words) == before, "logosd was cut off"


def comes_in_front():
    """Basecamp starts from another program's window, as from the Explorer's, and its own has to be in front of that one then [G1482]."""
    behind = []

    def started(how, title=MAIN_WINDOW):
        person.to_front(other)
        assert person.is_in_front(other), "the test's own window does not come in front"
        basecamp()
        window = until(10, "the window", lambda: person.find(title + "$"))[0]
        for _ in range(30):
            if person.is_in_front(window) and not person.u.IsIconic(window):
                return window
            time.sleep(0.1)
        behind.append(how)
        return window

    with person.another_window() as other:
        window = started("a start")
        started("it runs already")
        person.minimise(window)
        started("it runs, and is in the taskbar alone")
        open_managers()
        ask(APPS, "request_uninstall", SHIPPED, "Uninstall")
        # The window behind the question takes no keys: the question itself has to be the one in front.
        question = "Basecamp .* Uninstall Package.*"
        started("it runs, and asks something", question)
        person.minimise(window)
        asked = started("it runs, asks something, and is in the taskbar alone", question)
        if behind:
            answer("Uninstall", "no")
        else:
            for up in False, True:   # the person's next key, wherever Windows brings it
                person.key("Escape", up)
            until(5, "the question goes by the person's Esc", lambda: asked not in person.find(question + "$"))
            close_the_window()
            started("it runs, and its window is hidden")
    assert not behind, "not in front: " + "; ".join(behind)


def keep_the_rules():
    """The rules of prepare() for the next starts, which take over only what is in the person's own file."""
    with open(SESS + "/own-changes", "w", opener=lambda path, flags: os.open(path, flags, 0o600)) as f:
        for app in (APPS, PACKAGES):
            rule = f"policy add-rule --kind=allow --subject-instance=lcn_call --contract={app}"
            f.write(f"{rule} --action=discover\n"
                    f"{rule} --provider-module={app} --action=establish-route,renew-route,call,subscribe-event\n")


def leave_to_reopen(app):
    """What a window leaves in the session's folder that restarts for this app (ReopenApp.h)."""
    name, now = app.encode(), int(time.time() * 1000)
    assert len(name) < 24
    with open(SESS + "/open-after-restart.cbor", "wb", opener=lambda path, flags: os.open(path, flags, 0o600)) as f:
        f.write(b"\xa2\x63app" + bytes([0x60 + len(name)]) + name + b"\x65at_ms\x1b" + now.to_bytes(8, "big"))


def stop():
    must("daemon", "stop", "--wait", timeout=90)


def stop_after_crashes():
    """logosd counts the window's crashes as one series, a power cut among them too, and over its own starts. It starts the window eight times
    in a series, and waits longer before each. The series ends once the window has been there for a minute, or when somebody stops it. Where
    the views share the window's program it counts for the group, with a limit of its own."""
    must("module", "stop", "basecamp_shell", "--instance", "shell")
    if FORM_B:
        must("group", "clear-quarantine", "ui")
    stop()


def use_catalog(file):
    """logosctl names it by its digest alone, so the store has to have it too."""
    reload = ("catalog", "reload", "--storage", "local", "--file", file)
    stored = STORE + must(*reload)["digest"]
    if not os.path.exists(stored):
        shutil.copyfile(file, stored)
        os.chmod(stored, 0o600)
        must(*reload)


def power_goes():
    """Everything of Basecamp's ends at once, logosd first: it would start the window again."""
    def all_of_it():
        return [int(p) for p in os.listdir("/proc") if p.isdigit() and file_of(p).startswith(APP + "/")]
    for pid in pids_of("logosd") + all_of_it():
        with contextlib.suppress(ProcessLookupError):
            os.kill(pid, signal.SIGKILL)
    until(10, "everything has ended", lambda: not all_of_it())


def started_again():
    """Both managers open, as in the first start."""
    basecamp()
    open_managers()
    if modules()["intents"]["state"] != "ready":
        must("module", "start", "intents_module", "--instance", "intents")
    for app in (APPS, PACKAGES):
        has_the_catalog(app)
    time.sleep(1)
    assert "polish() loop" not in shell_log(), "a page that is not on the screen lays itself out without end"


class WebServer:
    """Has the catalogue's objects, and keeps what it was asked for."""

    def __init__(self):
        self.asked = asked = []

        class Answers(SimpleHTTPRequestHandler):
            def __init__(self, *args):
                super().__init__(*args, directory=CATALOG + "/objects")

            def log_request(self, code="-", size="-"):
                asked.append((self.path, int(code)))
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Answers)
        self.server.shutdown_request = self.server.close_request   # the Python for Windows here has no socket.shutdown
        self.address = "http://127.0.0.1:%d/" % self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()


def newer_catalog(by, address=None):
    """The file of the same catalogue, newer `by` that much; with `address`, a web server has the packages."""
    whole, _ = decode(open(CATALOG + "/catalog.cbor", "rb").read())
    whole["sequence"] += by
    for source in (entry["source"] for entry in whole["entries"] if address):
        assert source["storage"] == "local", source
        source.update(storage="https", object=(address + source["object"].hex()).encode())
    file = os.path.join(WORK, f"newer-{by}.cbor")
    open(file, "wb").write(encode(whole))
    return file


def test():
    prepare()
    must("daemon", "start", "--wait-ready", timeout=60)
    basecamp()
    window = time.monotonic()
    use_catalog(CATALOG + "/catalog.cbor")

    @step("the window is there, and an intents_module of the same contract runs, before the shell's own one starts")
    def _():
        now = modules()
        assert now["intents_twin"]["state"] == "ready" and now["intents"]["state"] != "ready", now
        open_managers()
        for app in (APPS, PACKAGES):
            has_the_catalog(app)
        time.sleep(max(0.0, HELD_BACK_S - (time.monotonic() - window)))
        assert modules()["intents"]["state"] != "ready", "nothing holds intents back"
        print(f"   held back for {time.monotonic() - window:.1f} s")
        must("module", "start", "intents_module", "--instance", "intents")

    with only(WINDOWS, "only the catalogue for Windows has such a package"):
        @step("a package that has nothing for Windows is refused without a sheet, and its row says so from then on")
        def _():
            # The catalogue names no systems, so nobody knows it before the package is looked into.
            def shows():
                r = row(PACKAGES, LINUX_ONLY)
                return r["row_action"], r["not_available_reason"], r["installed"]
            assert shows() == (0, 0, False), row(PACKAGES, LINUX_ONLY)      # Install
            got = call(PACKAGES, "request_install", {"package": LINUX_ONLY})
            print("  ", got)
            assert "incompatible-platform" in got["failure"]["message"], got
            assert shows() == (5, 3, False), row(PACKAGES, LINUX_ONLY)      # NotAvailable, PlatformMismatch
            assert not sheets("Install") and not files_below(SESS + "/state/modules", LINUX_ONLY)
            assert row(PACKAGES, PROBE_APP)["not_available_reason"] == 0, row(PACKAGES, PROBE_APP)
            assert not row(APPS, LINUX_ONLY), "App Manager lists what it could not look into as an app"

    @step("App Manager: an install that fails after the yes leaves nothing, and the other manager's request comes next")
    def _():
        archive = archive_of(SHIPPED_VIEW)
        ask(APPS, "request_install", SHIPPED, "Install")
        ask(PACKAGES, "request_install", PROBE_APP, version="1.0.0")
        time.sleep(1)
        assert len(sheets("Install")) == 1, "two sheets at once"
        os.rename(archive, archive + ".away")
        answer("Install", "yes")
        state, words = settled(APPS, SHIPPED)
        print(f"   {state}: {words}")
        assert state == 5 and words, (state, words)
        shown("Install", "the other manager's sheet", time.monotonic())
        answer("Install", "no")
        assert settled(PACKAGES, PROBE_APP)[0] in (3, 4), row(PACKAGES, PROBE_APP)
        os.rename(archive + ".away", archive)
        assert not any(m["module"] in (SHIPPED_VIEW, PROBE) for m in modules().values()), modules()

    @step("App Manager: install, a sheet, yes, and the app is there; then the other manager's request, and no")
    def _():
        ask(APPS, "request_install", SHIPPED, "Install")
        ask(PACKAGES, "request_install", PROBE_APP, version="1.0.0")
        answer("Install", "yes")
        assert settled(APPS, SHIPPED)[0] == 2, row(APPS, SHIPPED)
        shown("Install", "the other manager's sheet", time.monotonic())
        answer("Install", "no")
        assert settled(PACKAGES, PROBE_APP)[0] in (3, 4), row(PACKAGES, PROBE_APP)
        until(30, "installed", lambda: row(APPS, SHIPPED)["installed"], every=0.5)
        assert any(m["module"] == SHIPPED_VIEW for m in modules().values()), modules()
        named = re.findall(rf"the sheet to install {SHIPPED} names the key (.*)", shell_log())
        assert named and all(re.match(r"[0-9A-F]{4}( [0-9A-F]{4}){3}\b", k) for k in named), named   # whom the person is to trust
        if FORM_B:
            let_in_by_the_install()

    def behind_the_first_page(module):
        """The Runtime gives 100 modules at a time [G1546]."""
        listed = [m["module"] for m in modules().values()]
        assert listed.index(module) >= 100, (module, listed.index(module), len(listed))

    @step("App Manager: Open starts the app, which is on the second page of the Runtime's list")
    def _():
        behind_the_first_page(SHIPPED_VIEW)
        assert shipped_state() == "unloaded", shipped_state()
        if FORM_B:
            opens_in_the_running_window()
        else:
            start = open_app()
            until(20, SHIPPED_VIEW + " starts", lambda: shipped_state() != "unloaded", every=0.05)
            soon("the start", start)
            until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.2)

    @step("a view that is stopped by command leaves the stopped panel in its place, and stays the shell's")
    def _():
        opened = time.monotonic()   # the view's time began before
        panel = f'showing the stopped panel for "{SHIPPED}"'
        time.sleep(2)
        assert panel not in shell_log()
        must("module", "stop", SHIPPED_VIEW)
        until(10, "the stopped panel", lambda: panel in shell_log(), every=0.5)
        time.sleep(max(0.0, VIEW_TIMEOUT_S + 2 - (time.monotonic() - opened)))
        # Said of a view that had been there; its surface was deleted then, and the uninstall below used it.
        assert "Timed out waiting for " + SHIPPED not in shell_log()
        assert shell_log().count(panel) == 1 and runs("basecamp_shell")

    @step("a view that was stopped runs again by command")
    def _():
        starts_again(SHIPPED_VIEW)

    with only(not FORM_B, "the view is a part of the window's process there"):
        @step("a view that is stopped and started while the window is busy stays")
        def _():
            time.sleep(3)   # the window has it, and knows by which start it runs
            window = shell_process()
            os.kill(window, signal.SIGSTOP)
            try:
                must("module", "stop", SHIPPED_VIEW)
                until(20, "the view has ended", lambda: shipped_state() == "unloaded", every=0.1)
                start = threading.Thread(target=ctl, args=("module", "start", SHIPPED_VIEW))   # its answer may wait for the window
                start.start()
                until(20, "the view is started again", lambda: shipped_state() in ("loaded", "ready"), every=0.05)
            finally:
                os.kill(window, signal.SIGCONT)
            start.join()
            time.sleep(8)   # the window hears now that the first one has ended
            assert runs(SHIPPED_VIEW), f"it was stopped with the first one: {[m for m in modules().values() if m['module'] == SHIPPED_VIEW]}"
            said = [l for l in shell_log().splitlines() if "the view" in l and "has ended:" in l]
            print("".join(f"   {l}\n" for l in said), end="")

    @step("Package Manager: install, and a sheet that is closed; then yes")
    def _():
        ask(PACKAGES, "request_install", PROBE_APP, "Install", version="1.0.0")
        answer("Install", "closed")
        assert settled(PACKAGES, PROBE_APP)[0] in (3, 4), row(PACKAGES, PROBE_APP)
        assert not any(m["module"] == PROBE for m in modules().values()), "installed after a closed sheet"
        ask(PACKAGES, "request_install", PROBE_APP, "Install", version="1.0.0")
        answer("Install", "yes")
        assert settled(PACKAGES, PROBE_APP)[0] == 2, row(PACKAGES, PROBE_APP)
        until(30, "installed", lambda: any(m["module"] == PROBE for m in modules().values()), every=0.5)
        time.sleep(1)
        behind_the_first_page(SHIPPED_VIEW)
        assert runs(SHIPPED_VIEW) and "its tab is closed" not in shell_log(), "the open app went with a change of the list"

    with only(FORM_B, "each view has a process of its own, so no app needs another window"), only(not WINDOWS, "Python has no AF_UNIX there, so nobody can change what logosd answers"):
        @step("an app that the running window cannot take: \"Not now\" changes nothing, \"Restart window\" opens it")
        def _():
            opens_after_a_restart()
            for module in (PROBE_VIEW, PROBE):   # its backend is what the next steps ask, without a window
                must("module", "stop", module)
            open_app()
            until(30, SHIPPED_VIEW + " runs in the new window", lambda: runs(SHIPPED_VIEW), every=0.2)

    @step("an installed app may neither register nor ask for a confirmation, and has no intent it did not declare")
    def _():
        must("module", "start", PROBE, "--instance", probe_instance())
        until(30, "the probe runs", lambda: runs(PROBE), every=0.5)
        for method in ("register_handler", "register_presenter", "confirm_install"):
            stage, text = probe(method)
            assert stage in ("route", "call") and text.startswith("NOT_AUTHORISED"), (method, stage, text)
        stage, text = probe("invoke_intent")
        assert stage == "answer" and "not-declared" in text, (stage, text)
        assert not sheets("Install"), "a sheet for a request that was refused"

    @step("the backend runs in a process of its own, the view in the window's")
    def _():
        def ready():
            return {i for i, m in modules().items() if m["state"] == "ready"}

        def processes():   # logosd says no module's name with them
            return {h["pid"] for h in must("host-stats")["hosts"]}
        until(30, "both run", lambda: runs(SHIPPED_VIEW) and runs(PROBE), every=0.5)
        had, programs, backend = ready(), {pid: program_of(pid) for pid in processes()}, probe_instance()
        if FORM_B:
            ui = window_group()
            assert SHIPPED_VIEW in [m["module"] for m in ui["live_members"]] and program_of(ui["host_pid"]) == "lcn-qt-host", ui
        must("module", "stop", PROBE, "--instance", backend)
        ended = until(10, "the backend's process ends", lambda: set(programs) - processes(), every=0.3)
        assert [programs[pid] for pid in ended] == ["logos-module-host"], (ended, programs)
        assert ready() == had - {backend}, had ^ ready()
        starts_again(PROBE, "--instance", backend)

    @step("an upgrade is refused at once, without a sheet")
    def _():
        ask(APPS, "request_upgrade", PROBE_APP, target_version="1.1.0")
        state, words = settled(APPS, PROBE_APP)
        print(f"   {state}: {words}")
        assert state == 5 and words, (state, words)
        assert not sheets("Upgrade") and not sheets("Install"), "a sheet for an upgrade"

    @step("no online command changes who may ask for a confirmation")
    def _():
        value = os.path.join(WORK, "value.cbor")
        open(value, "wb").write(encode({}))
        for instance in ("intents", "intents_twin"):
            for command in (("config", "stage", instance, "@" + value), ("config", "apply", instance),
                            ("permissions", "set", instance, "--clear")):
                rc, _, text = ctl(*command)
                print(f"   {' '.join(command[:3])}: exit {rc}: {text[:200]}")
                assert rc == 4, f"{command}: exit {rc}, not refused"

    @step("no route goes to the other intents_module")
    def _():
        routes = [r for r in must("route", "ls")["routes"] if r.get("module") == "intents_module"]
        print("   routes to intents_module:", len(routes))
        assert routes and not any("intents_twin" in json.dumps(r) for r in routes), routes

    @step("after a restart of intents_module the sheet of before is gone, and both managers' requests are answered again")
    def _():
        ask(PACKAGES, "request_uninstall", PROBE_APP, "Uninstall")
        # The shell asks whether an instance of the module runs. It may have started it again before anybody sees it stopped.
        loads = lambda: shell_log().count("intents_module stopped; loading it again")
        before = loads()
        must("module", "stop", "intents_module", "--instance", "intents_twin")
        must("module", "stop", "intents_module", "--instance", "intents")
        until(60, "the shell starts it again", lambda: loads() > before and modules()["intents"]["state"] == "ready", every=0.3)
        until(20, "the sheet of before is gone", lambda: not sheets("Uninstall"), every=0.3)
        assert settled(PACKAGES, PROBE_APP)[0] == 7, row(PACKAGES, PROBE_APP)   # not known; till then it is asked for already
        for manager, name in ((APPS, SHIPPED), (PACKAGES, PROBE_APP)):
            ask(manager, "request_uninstall", name, "Uninstall")
            answer("Uninstall", "no")
            assert settled(manager, name)[0] in (3, 4), row(manager, name)
        assert "could not be claimed again" not in shell_log(), "the shell gave its role up"
        open_app()   # refused as not-declared, had the shell not told the module again who asks for what

    @step("each manager uninstalls after a yes, the second right after the first")
    def _():
        ask(APPS, "request_uninstall", SHIPPED, "Uninstall")
        ask(PACKAGES, "request_uninstall", PROBE_APP)
        answer("Uninstall", "yes")
        assert settled(APPS, SHIPPED)[0] == 2, row(APPS, SHIPPED)
        shown("Uninstall", "the other manager's sheet", time.monotonic())
        answer("Uninstall", "yes")
        assert settled(PACKAGES, PROBE_APP)[0] == 2, row(PACKAGES, PROBE_APP)
        for manager, name, module in ((APPS, SHIPPED, SHIPPED_VIEW), (PACKAGES, PROBE_APP, PROBE)):
            until(60, name + " is gone", lambda: not any(m["module"] == module for m in modules().values()), every=0.5)
            until(30, name + " is not installed", lambda: not row(manager, name)["installed"], every=0.5)
        if FORM_B:
            assert window_group()["runtime_admissions"] == [], "still trusted with the window"

    @step("an app whose install stopped in between: opening it asks to finish the setup, and then it opens; it can be uninstalled as well")
    def _():
        # After its package, and after the instance of its own program: by command, as an install leaves it that ended there.
        def stopped_after(*made):
            must("package", "install", PROBE_APP, "1.0.0")
            for module in made:
                must("module", "create", module, "--package", PROBE_APP + "@1.0.0", "--placement", "process" if WINDOWS else "sandbox")

        def there():
            return sorted(m["module"] for m in modules().values() if m["module"] in (PROBE, PROBE_VIEW))

        for made in [], [PROBE]:
            stopped_after(*made)
            link("basecamp://app/" + PROBE_APP)
            answer("Set Up", "no")
            time.sleep(2)
            assert there() == made, there()
            link("basecamp://app/" + PROBE_APP)
            answer("Set Up", "yes")
            until(60, PROBE_APP + " opens", lambda: runs(PROBE) and runs(PROBE_VIEW), every=0.5)
            assert there() == [PROBE, PROBE_VIEW], there()
            assert not person.find("Couldn.t"), "a notice"
            uninstall(PROBE_APP)
            until(60, PROBE_APP + " is gone", lambda: not there(), every=0.5)
        for made in [], [PROBE]:
            stopped_after(*made)
            until(30, "Package Manager knows it", lambda: row(PACKAGES, PROBE_APP)["installed"], every=0.5)
            uninstall(PROBE_APP)
            assert not there(), there()

    with only(not WINDOWS, "Python has no such sockets there"):
        @step("logosd has no place free for a moment, again and again, while an app is installed and uninstalled: both go on")
        def _():
            with all_places_taken():
                for word, more in ("Install", {"version": "1.0.0"}), ("Uninstall", {}):
                    ask(PACKAGES, "request_" + word.lower(), PROBE_APP, **more)   # its sheet may be late here
                    answer(word, "yes")
                    assert settled(PACKAGES, PROBE_APP)[0] == 2, row(PACKAGES, PROBE_APP)
                    until(30, f"{word} is done", lambda: row(PACKAGES, PROBE_APP)["installed"] == (word == "Install"), every=0.5)
            left = [m for m in modules().values() if m["module"] in (PROBE, PROBE_VIEW)]
            assert not left and not person.find("Couldn.t"), left

    with only(not WINDOWS, "it needs the mouse"):
        @step("App Manager's page: Install in an app's details, and once it is there Uninstall in the same details")
        def _():
            show_apps()
            person.click(*tile(SHIPPED))
            until(10, "the details", lambda: call(APPS, "get_view_state")["selected_app_name"] == SHIPPED, every=0.5)
            assert not person.look_for(UNINSTALL, *DETAILS), "Uninstall for an app that is not there"
            press_in_the_details(INSTALL, "Install")
            answered("Install", SHIPPED, True)
            press_in_the_details(UNINSTALL, "Uninstall")
            answered("Uninstall", SHIPPED, False)
            until(15, "Install again", lambda: person.look_for(INSTALL, *DETAILS), every=0.5)
            show_apps()   # and the details close with the page

        @step("Package Manager's page: Install in a package's details, and once it is there Uninstall in the same details")
        def _():
            link("basecamp://app/app_manager_ui")
            time.sleep(1)
            link("basecamp://app/package_manager_ui")
            time.sleep(1)
            assert not person.look_for(INSTALL, *DETAILS), "details that nobody opened"
            person.click(*line(SHIPPED))
            press_in_the_details(INSTALL, "Install")
            answered("Install", SHIPPED, True)
            until(15, "no Install for what is there", lambda: not person.look_for(INSTALL, *DETAILS), every=0.5)
            time.sleep(1)
            person.click(*PACKAGE_UNINSTALL)
            answered("Uninstall", SHIPPED, False)
            until(15, "Install again", lambda: person.look_for(INSTALL, *DETAILS), every=0.5)

        @step("App Manager's page: Uninstall in the menu of an app's tile")
        def _():
            install(SHIPPED, APPS)
            show_apps()
            page = 350, 210   # right of the sidebars, and below the tabs
            assert not person.look_for(UNINSTALL, *page), "an \"Uninstall\" without a menu"
            person.click(*tile(SHIPPED), button=3)
            person.click(*until(10, "the menu", lambda: person.look_for(UNINSTALL, *page), every=0.5))
            answered("Uninstall", SHIPPED, False)

    @step("Basecamp again, without a catalogue: one that is added is in both managers' lists, and nobody presses Reload")
    def _():
        keep_the_rules()
        stop()
        # prepare() made this session and no Basecamp, so this start keeps nothing that was set in it. The next one does.
        basecamp()
        open_managers()
        time.sleep(1)
        before = [row(app, PROBE_APP) for app in (APPS, PACKAGES)]
        use_catalog(CATALOG + "/catalog.cbor")
        assert before == [None, None], before
        for app in (APPS, PACKAGES):
            has_the_catalog(app)

    @step("Basecamp again: nothing of the removed apps is left, and one comes from a web server")
    def _():
        stop()
        must("daemon", "config", "module-config", "https_fetch", "--patch-json", '{"allow_insecure_loopback_for_tests": true}')
        leave_to_reopen(SHIPPED)   # it was removed: the window comes without it, and does not meet the name again
        started_again()
        assert not os.path.exists(SESS + "/open-after-restart.cbor") and not runs(SHIPPED_VIEW), modules()
        left = files_below(SESS + "/state", SHIPPED_VIEW, PROBE, SHIPPED, PROBE_APP)
        assert not left, left[:5]
        web = WebServer()
        use_catalog(newer_catalog(1, web.address))
        assert modules()["https_fetch"]["state"] == "ready", "it starts with Basecamp: " + str(modules()["https_fetch"])
        has_the_catalog(APPS)
        install(SHIPPED, APPS)
        has_the_catalog(PACKAGES)
        install(PROBE_APP, version="1.0.0")   # for the steps after the next start
        print("   asked of the server:", web.asked)
        assert [code for _, code in web.asked if code in (200, 206)], web.asked
        # It goes on answering: after the next start App Manager looks into the packages again.

    with only(WINDOWS, "which program may come in front is a rule of Windows' own"):
        @step("Basecamp comes in front of the window that it is started from: at a start, when it runs already, and out of the taskbar")
        def _():
            stop()
            comes_in_front()

    @step("Basecamp again: the app is still there, and opens")
    def _():
        stop()
        started_again()
        assert row(APPS, SHIPPED)["installed"], row(APPS, SHIPPED)
        host = window_group()["host_pid"] if FORM_B else None
        open_app()
        until(60, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW) and runs("basecamp_shell"), every=0.3)
        if FORM_B:
            assert window_group()["host_pid"] == host and not sheets(RESTART), window_group()

    with only(FORM_B, "each view has a process of its own, so no app is left to the next window"):
        @step("logosd starts the window again: the old program ends, and the new one opens the app that was left to it")
        def _():
            old = window_group()["host_pid"]
            must("module", "stop", SHIPPED_VIEW)   # so that nothing but the file brings it back
            until(10, "it is stopped", lambda: not runs(SHIPPED_VIEW), every=0.2)
            leave_to_reopen(SHIPPED)
            must("group", "stop", "ui", "--start-again")
            until(60, "the app in the new window",
                  lambda: (g := window_group())["host_alive"] and g["host_pid"] != old and runs("basecamp_shell") and runs(SHIPPED_VIEW), every=0.3)
            new = window_group()["host_pid"]
            until(10, "the new window's program is the only one", lambda: pids_of("lcn-qt-host") == [new], every=0.3)
            assert not os.path.exists(SESS + "/open-after-restart.cbor") and not sheets(RESTART)
            open_managers()   # it had only the app to open

    @step("the app in front may ask for a file; the dialog goes when the app is left or ends, and one that was left gets none")
    def _():
        show_probe()
        asked = file_question()
        assert file_dialogs(), "no dialog for the app in front: " + file_answer(asked)
        link("basecamp://app/app_manager_ui")
        until(10, "the dialog goes with the app that asked", lambda: not file_dialogs())
        assert file_answer(asked) == "CANCELLED"
        no_file()
        show_probe()
        settings = call(APPS, "manage_repositories", {})
        assert "handle" in settings, settings
        time.sleep(2)
        no_file()
        show_probe()
        asked = file_question()
        person.close(until(5, "a dialog again, in front again", file_dialogs)[0])
        assert file_answer(asked) == "CANCELLED"
        file_question()
        until(5, "a dialog", file_dialogs)
        must("module", "stop", PROBE_VIEW)
        until(10, "the dialog goes with the program that asked", lambda: not file_dialogs())

    @step("an app that comes behind another page gets no file dialog, before somebody opens it")
    def _():
        link("basecamp://app/app_manager_ui")
        time.sleep(1)
        starts_again(PROBE_VIEW)
        time.sleep(2)   # and is in its tab
        no_file()
        show_probe()
        asked = file_question()
        person.close(until(5, "a dialog once it is in front", file_dialogs)[0])
        assert file_answer(asked) == "CANCELLED"

    with only(not WINDOWS, "it needs the mouse"):
        def other_layout():
            person.press(person.find(MAIN_WINDOW)[0], ["ctrl+shift+l"])
            time.sleep(1)

        def beside_the_other():
            """The app is opened beside the probe's. Where the probe's picture is."""
            open_app()
            until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.3)
            time.sleep(1)
            other_layout()
            return until(10, "the probe's view beside the other", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)

        @step("side by side: the app that is clicked may ask for a file, and so may the one that stays when the other is closed")
        def _():
            x, y = beside_the_other()
            other, close_other = (980, 1262) if x < 683 else (386, 669)
            no_file()                    # the other was opened last
            person.click(x, y + 100)
            time.sleep(1)
            gets_a_file()
            person.click(other, y)
            time.sleep(1)
            no_file()
            person.click(close_other, 36)
            until(10, "the other is closed", lambda: not runs(SHIPPED_VIEW), every=0.3)
            time.sleep(1)
            gets_a_file()
            other_layout()
            gets_a_file()

        with only(not FORM_B, "the view is a part of the window's process there, and ends as fast as that goes on"):
            @step("an app that is opened again while its view still ends, two seconds after the X: it opens")
            def _():
                must("module", "stop", PROBE_VIEW)
                until(10, "the view has ended", lambda: not any(m["module"] == PROBE_VIEW and m["state"] != "unloaded" for m in modules().values()))
                others = view_processes()
                starts_again(PROBE_VIEW)
                view, = view_processes() - others
                time.sleep(1)
                x, _ = beside_the_other()
                os.kill(view, signal.SIGSTOP)
                goes_on = threading.Timer(2, os.kill, (view, signal.SIGCONT))
                goes_on.start()
                person.click(669 if x < 683 else 1262, 36)
                until(1, "its view is to end", lambda: any(m["module"] == PROBE_VIEW and m["state"] == "stopping" for m in modules().values()))
                start = time.monotonic()
                link("basecamp://app/" + PROBE_APP)
                until(15, "it is there again", lambda: runs(PROBE_VIEW) and person.look_for(PROBE_BLUE, 93, 40), every=0.2)
                print(f"   it was there after {time.monotonic() - start:.1f} s")
                goes_on.join()
                other_layout()
                show_probe()
                gets_a_file()

        @step("Ctrl+W closes the app that has the keyboard, and nothing on a manager's page")
        def _():
            open_app()
            until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.3)
            time.sleep(1)
            person.click(683, 500)   # into the app
            link("basecamp://app/package_manager_ui")
            time.sleep(1)
            person.press(main_window()[0], ["ctrl+w"])
            time.sleep(2)
            assert runs(SHIPPED_VIEW) and runs(PROBE_VIEW) and runs("package_manager_ui_view"), modules()
            person.click(*WORKSPACE)
            time.sleep(1)
            person.click(683, 500)
            person.press(main_window()[0], ["ctrl+w"])
            until(10, "the app is closed", lambda: not runs(SHIPPED_VIEW), every=0.3)
            time.sleep(1)
            gets_a_file()   # the other one is in front, and was not closed

    with only(WINDOWS, "the one before has it, with the mouse"):
        @step("Ctrl+W and Ctrl+F4 close the app in front, and nothing on a manager's page")
        def _():
            for key in "ctrl+w", "ctrl+F4":
                open_app()
                until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.3)
                link("basecamp://app/package_manager_ui")
                time.sleep(1)
                person.press(main_window()[0], [key])
                time.sleep(2)
                assert runs(SHIPPED_VIEW) and runs(PROBE_VIEW) and runs("package_manager_ui_view"), modules()
                open_app()
                time.sleep(1)
                person.press(main_window()[0], [key])
                until(10, "the app is closed by " + key, lambda: not runs(SHIPPED_VIEW), every=0.3)
                time.sleep(1)
                gets_a_file()   # the other one is in front, and was not closed

    @step("an app whose tab is closed ends, its background part too, and behind a hidden window it goes on; one that is opened again while its "
          "background part still ends has both")
    def _():
        def state():
            return next(m["state"] for m in modules().values() if m["module"] == PROBE)

        def was_asked():   # the program that runs now: it counts
            return call(PROBE, "answer", instance=probe_instance())["number"] > 0

        def programs():
            return {h["pid"] for h in must("host-stats")["hosts"] if program_of(h["pid"]) == "logos-module-host"}
        show_probe()
        gets_a_file()
        close_the_window()
        assert runs(PROBE) and runs(PROBE_VIEW) and was_asked(), modules()
        basecamp()
        until(5, "the window is back", main_window)
        show_probe()
        gets_a_file()
        person.press(main_window()[0], ["ctrl+w"])
        until(20, "both have ended", lambda: not runs(PROBE_VIEW) and state() == "unloaded", every=0.3)
        others = programs()
        show_probe()
        assert not was_asked(), "its background part is the one of before"
        gets_a_file()
        backend, = programs() - others
        goes(backend, False)
        goes_on = threading.Timer(3, goes, (backend, True))
        goes_on.start()
        person.press(main_window()[0], ["ctrl+w"])
        until(3, "its background part is to end", lambda: state() == "stopping", every=0.05)
        start = time.monotonic()
        link("basecamp://app/" + PROBE_APP)
        until(20, "it is there again", lambda: runs(PROBE_VIEW) and runs(PROBE), every=0.2)
        print(f"   it was there after {time.monotonic() - start:.1f} s")
        goes_on.join()
        time.sleep(1)
        assert not was_asked(), "its background part is the one of before"
        gets_a_file()
        assert not person.find("Couldn.t Load App"), "a notice"

    @step("the app whose tab comes to the front because the one before it is gone may ask for a file")
    def _():
        open_app()
        until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.3)
        time.sleep(1)
        no_file()
        uninstall(SHIPPED)
        time.sleep(1)
        asked = file_question()
        person.close(until(5, "a dialog", file_dialogs)[0])
        assert file_answer(asked) == "CANCELLED"

    @step("a link to an app that nobody has takes nothing from the app in front")
    def _():
        show_probe()
        gets_a_file()
        link("basecamp://app/an_app_that_nobody_has")
        time.sleep(3)
        for notice in person.find("Couldn.t Load App"):   # it would be in front of the window
            person.close(notice)
        gets_a_file()

    with only(not WINDOWS, "it needs the mouse"):
        @step("somebody who comes back from a manager's page has the app of the front tab in front again")
        def _():
            show_probe()
            link("basecamp://app/package_manager_ui")
            time.sleep(1)
            no_file()
            person.click(*WORKSPACE)
            time.sleep(1)
            gets_a_file()

        with only(not FORM_B, "the view is a part of the window's process there"):
            @step("an app that is uninstalled while it opens again and its view of before still ends: it is gone, and nothing opens it any more")
            def _():
                install(SHIPPED)
                others = view_processes()
                open_app()
                until(30, SHIPPED_VIEW + " runs", lambda: runs(SHIPPED_VIEW), every=0.3)
                view, = view_processes() - others
                time.sleep(1)
                os.kill(view, signal.SIGSTOP)
                goes_on = threading.Timer(6, os.kill, (view, signal.SIGCONT))
                goes_on.start()
                person.press(main_window()[0], ["ctrl+w"])
                until(2, "its view is to end", lambda: shipped_state() == "stopping")
                waits = f"basecamp_shell: {SHIPPED} waits a moment"
                before = shell_log().count(waits)
                of_a_removed_app = lambda: len(re.findall("basecamp_shell: start_module failed .*: not authorised", shell_log()))
                were = of_a_removed_app()
                link("basecamp://app/" + SHIPPED)
                until(5, "Basecamp waits for the view's end", lambda: shell_log().count(waits) > before)
                ask(PACKAGES, "request_uninstall", SHIPPED, "Uninstall")
                answer("Uninstall", "yes")
                assert settled(PACKAGES, SHIPPED)[0] == 2, row(PACKAGES, SHIPPED)
                tries = shell_log().count(waits)
                goes_on.join()
                until(30, SHIPPED + " is gone", lambda: shipped_state() is None, every=0.3)
                time.sleep(2)
                assert shell_log().count(waits) == tries and of_a_removed_app() == were, "it is still tried"   # the sheet about it comes half a minute later
                assert not person.find("Couldn.t Load App"), "a notice about an app that was uninstalled"
                gets_a_file()

    @step("an app that asks for a secret waits until somebody opens it, behind a manager's page and behind the settings")
    def _():
        def answer_it():
            person.close(until(10, "the question", secret_questions)[-1])
            stage, text = probed("prompt_secret", asked)
            assert stage == "answer" and "declined" in text, (stage, text)
            assert WINDOWS or not person.has_a_mark(), "the mark stays"

        def nobody_is_asked(where):
            time.sleep(3)
            assert not secret_questions(), "a question over " + where
            assert WINDOWS or person.has_a_mark(), "no mark on the app that waits, behind " + where

        link("basecamp://app/app_manager_ui")
        must("module", "stop", PROBE_VIEW)
        starts_again(PROBE_VIEW)
        time.sleep(1)
        assert WINDOWS or not person.has_a_mark(), "a mark, and nobody waits"
        asked = ask_as_probe("prompt_secret")
        nobody_is_asked("App Manager's page, by an app that came behind it")
        show_probe()
        answer_it()
        link("basecamp://app/app_manager_ui")   # from where a person goes on; and no window has the focus since the question's is gone
        assert "handle" in call(APPS, "manage_repositories", {})
        time.sleep(2)
        asked = ask_as_probe("prompt_secret")
        nobody_is_asked("the settings")
        show_probe()
        answer_it()

    with only(WINDOWS, "launcher_own_rules_apps.py has this, and more of it"):
        @step("a rule against an app: a version with another contract waits for a restart, and then the rule is for that contract too")
        def _():
            def denied():
                """The contracts that the command line may call something of no more."""
                return [r["scopes"][0]["contract"]["schema_root"] for r in must("policy", "show")["rules"]
                        if r["kind"] == "deny" and r["subject"] == {"instances": ["lcn_call"]}]

            use_catalog(newer_catalog(2))
            open_managers()
            contract = until(10, "the app's contract is there",
                             lambda: files_below(SESS + "/state", "intents_probe_view" + os.sep + "backend.lcnbd"), every=0.5)[0]
            must("policy", "add-rule", "--kind", "deny", "--subject-instance", "lcn_call", "--action", "call", "--method", "answer",
                 "--contract", "@" + contract)
            first = denied()
            assert len(first) == 1, first
            stop()
            started_again()   # which writes the rule into the person's own file
            assert denied() == first, denied()
            uninstall(PROBE_APP)
            install(PROBE_APP, version="1.1.0")
            words = f"One of your rules is for {PROBE_APP}. Restart Basecamp to open it."
            before = shell_log().count(words)
            link("basecamp://app/" + PROBE_APP)
            until(20, "the shell says why", lambda: shell_log().count(words) > before, every=0.3)
            assert not sheets(RESTART) and not runs("intents_probe_view"), modules()
            stop()
            started_again()
            assert set(denied()) > set(first), denied()
            link("basecamp://app/" + PROBE_APP)
            until(60, "the app runs", lambda: runs("intents_probe_view") and runs("basecamp_shell"), every=0.3)
            stop()
            with open(SESS + "/own-changes", encoding="utf-8") as f:
                kept = [line for line in f if "--kind deny" not in line]
            with open(SESS + "/own-changes", "w", encoding="utf-8") as f:   # the file stays the person's
                f.writelines(kept)
            started_again()
            assert not denied(), denied()

    with only(not WINDOWS, "it needs the mouse"):
        @step("a logosd that stands still: the window goes on for whoever clicks in it")
        def _():
            def alike(one, other):
                return sum(a != b for a, b in zip(one, other)) < len(one) / 50

            pages, longest = {}, 0.0
            person.click(*SETTINGS)
            person.click(*DASHBOARD)   # a step before this one left the settings at another section
            for button in (WORKSPACE, SETTINGS, APPS_INSPECTOR, MODULE_INSPECTOR):
                person.click(*button)
                time.sleep(2)
                pages[button] = person.page()
            assert not any(alike(*two) for two in itertools.combinations(pages.values(), 2)), "two of the pages look the same"
            person.click(*DASHBOARD)
            logosd, = pids_of("logosd")
            os.kill(logosd, signal.SIGSTOP)
            try:
                for button in 6 * (SETTINGS, WORKSPACE) + (SETTINGS,) + 3 * (APPS_INSPECTOR, MODULE_INSPECTOR):   # with what they showed
                    person.click(*button)
                    start = time.monotonic()
                    until(60, "the page that was clicked", lambda: alike(person.page(), pages[button]), every=0.05)
                    longest = max(longest, time.monotonic() - start)
                    time.sleep(0.7)
            finally:
                os.kill(logosd, signal.SIGCONT)
            print(f"   the longest that a click waited for its page: {longest:.1f} s")
            assert longest < 2, "the window stood still"
            until(30, "logosd goes on", lambda: runs("basecamp_shell"))

    @step("the first X says that Basecamp goes on, and its sheet can end Basecamp instead")
    def _():
        with_window()
        sheet = first_x()
        time.sleep(1)   # it takes no yes in its first half second
        person.press(sheet, ["shift+Tab", "space"])
        has_ended("\"Quit Basecamp\"")
        ended_in_order(started_again)

    @step("Basecamp ends in order with the sheet of the first X open")
    def _():
        with_window()
        first_x()
        words = "ended unexpectedly"
        before = shell_log().count(words)
        stop()
        assert shell_log().count(words) == before, "the window's program crashed"
        started_again()

    @step("the X hides the window and Basecamp goes on; a start brings the window back, and so does a link")
    def _():
        person.press(first_x(), ["Escape"])
        until(10, "the window goes", lambda: not main_window())
        basecamp()
        until(5, "the window is back", main_window)
        process = shell_process()
        for back in (basecamp, lambda: link("basecamp://app/app_manager_ui")):
            close_the_window()
            back()
            until(5, "the window is back", main_window)
        assert shell_process() == process, "another window"

    with only(not WINDOWS, "Windows has no such key"):
        @step("Ctrl+Q ends Basecamp, and an app that is open then, its background part too")
        def _():
            window = with_window()
            show_probe()
            start = time.monotonic()
            person.press(window, ["ctrl+q"])
            until(10, "the window goes", lambda: not main_window(), every=0.05)
            soon("the window's end", start)
            has_ended("Ctrl+Q")
            assert "did not end Basecamp at the Quit" not in shell_log()
            ended_in_order(started_again)
            came_not_back()

        @step("a Quit that logosd does not answer: the X takes the window away all the same; then it comes back and says so, and Basecamp goes on")
        def _():
            with_window()
            close_the_window()
            basecamp()
            show_probe()
            kept, panel = SESS + "/window-hidden", f'showing the stopped panel for "{PROBE_APP}"'
            before = shell_log().count(panel)

            def quits():
                until(10, "the app is stopped", lambda: not runs(PROBE_VIEW))
                time.sleep(1)
                assert not os.path.exists(kept), "a window that quits is kept as a hidden one"
                assert shell_log().count(panel) == before, "a tab that says at a Quit that its app is stopped"
            until(5, "the window", main_window)
            there, sheet = quit_fails_behind(DeafToAQuit(), person.close, quits)
            assert there, "the window does not come back by itself"
            assert not os.path.exists(kept), "a window that came back is kept as a hidden one"
            until(5, "the stopped app says so in its tab", lambda: shell_log().count(panel) == before + 1)
            assert not runs(PROBE_VIEW), modules()
            keep_open(sheet)
            close_the_window()
            basecamp()
            person.press(until(5, "the window is back", main_window)[0], ["ctrl+q"])
            has_ended("the second Ctrl+Q")
            ended_in_order(started_again)

    @step("a logosd that stands still at a Quit: Basecamp says so, its apps go on, and it does not end once logosd goes on")
    def _():
        with_window()
        link("basecamp://app/" + PROBE_APP)
        until(60, "the app runs", lambda: runs(PROBE_VIEW))
        process = shell_process()
        for put_away in person.close, person.minimise:
            there, sheet = quit_fails_behind(logosd_stands_still(), put_away)
            keep_open(sheet)
            # On X a window that leaves the taskbar takes the keys, so there it stays.
            assert there == (WINDOWS or put_away == person.close), f"after {put_away.__name__} the window was there: {there}"
        time.sleep(5)
        assert shell_process() == process and main_window(), "Basecamp ends after \"Keep open\""
        assert runs(PROBE_VIEW), modules()

    @step("the end of the computer's session ends Basecamp, with its window hidden too, and the next start shows the window"
          + (", without the app that was open" if WINDOWS else " and the app that was open"))
    def _():
        window = with_window()
        show_probe()
        close_the_window()
        person.log_out(window)
        has_ended("the session's end")
        ended_in_order(started_again)
        if WINDOWS:
            came_not_back()
        else:   # logosd was told to end, and nobody has quit Basecamp
            until(20, "the app's tab", lambda: tabs() == [PROBE_APP] and runs(PROBE) and runs(PROBE_VIEW), every=0.5)
        until(5, "the window", main_window)

    def says_no():
        """To the manager's install, and the manager has heard it: until then it takes the next request for the same one."""
        answer("Install", "no")
        assert settled(APPS, SHIPPED)[0] in (3, 4), row(APPS, SHIPPED)

    with only(WINDOWS, "two others have it, with the icon and without one"):
        @step("a hidden window: what apps ask waits, and comes one after another once the window is back")
        def _():
            with_window()
            show_probe()
            close_the_window()
            no_file()
            asked = ask_as_probe("prompt_secret")
            ask(APPS, "request_install", SHIPPED)
            time.sleep(4)
            assert not person.find("Basecamp"), "a window"
            basecamp()
            says_no()
            person.close(until(10, "the question", secret_questions)[-1])
            stage, text = probed("prompt_secret", asked)
            assert stage == "answer" and "declined" in text, (stage, text)
            person.minimise(main_window()[0])
            ask(APPS, "request_install", SHIPPED)
            time.sleep(4)
            assert not sheets("Install"), "a sheet without its window"
            basecamp()
            says_no()

    with only(not WINDOWS, "the icon and its message are Windows' own: a person looks at them, and there is always a place for it"):
        @step("a hidden window and no icon: an app that asks is told to open the window, and nothing comes on the screen")
        def _():
            with_window()
            show_probe()
            close_the_window()
            no_file()
            stage, text = probe("prompt_secret")
            assert stage == "answer" and "unavailable" in text and CLOSED in text, (stage, text)
            ask(APPS, "request_install", SHIPPED)
            state, message = settled(APPS, SHIPPED)
            print(f"   the manager heard {state}: {message}")
            assert state == 5 and CLOSED in message, (state, message)
            assert not person.find("Basecamp"), "a window"
            basecamp()
            until(5, "the window is back", main_window)
            time.sleep(1)
            assert not sheets("Install") and not secret_questions(), "what was refused comes all the same"

        @step("a hidden window and an icon: what an app asks waits, the icon says so once, and the window comes back with a click on either")
        def _():
            with_window()
            stop()
            with person.place_for_icons() as icon:
                started_again()
                open_managers()
                show_probe()
                link("basecamp://app/app_manager_ui")
                time.sleep(1)
                marked = lambda: person.look_for(WAITS_RED, *ICONS)

                def is_told(ask):
                    """What it brings on the screen: the icon's message, and nothing else. A program that was started again puts its icon back
                    into the panel at some time, and that is a window too."""
                    before = person.on_the_screen()
                    ask()
                    start = time.monotonic()
                    until(40, "the icon has its mark", marked, every=0.3)
                    soon("the icon's mark", start)
                    time.sleep(1.5)
                    assert not person.find("Basecamp .*(Package|Enter password)"), "a sheet without its window"
                    new = {w: person.place(w) for w in person.on_the_screen() - before}
                    print("   new on the screen:", list(new.values()))
                    return [w for w, place in new.items() if place[2] > 24]

                close_the_window()
                assert not marked(), "a mark, and nobody waits"
                asked = []
                message, = is_told(lambda: asked.append(ask_as_probe("prompt_secret")))
                person.click(*person.middle(message))
                until(5, "the window is back after a click on the message", main_window)
                assert not marked(), "the mark stays"
                time.sleep(2)
                assert not secret_questions(), "a secret of an app that is not in front"
                show_probe()
                person.close(until(10, "the question", secret_questions)[-1])
                stage, text = probed("prompt_secret", asked[0])
                assert stage == "answer" and "declined" in text, (stage, text)

                close_the_window()
                assert len(is_told(lambda: asked.append(ask_as_probe("prompt_secret")))) == 1, "no message the next time"
                time.sleep(12)   # the first message goes by itself
                assert not is_told(lambda: ask(APPS, "request_install", SHIPPED)), "a second message"
                assert not main_window(), "the window came by itself"

                # The window's program ends meanwhile, as an app could make it. intents_module cancels what waited, and what is asked before the
                # new one is there for it. For the next there is no second message.
                process = shell_process()
                kill(process)
                until(60, "another process has the window", lambda: runs("basecamp_shell") and shell_process() not in (None, process), every=0.5)
                asks_until_it_waits = lambda: until(40, "a request that waits", lambda: marked() or call(APPS, "request_install", {"name": SHIPPED}) and None, every=2)
                assert not is_told(asks_until_it_waits), "told again after the window ended"

                # Minimised, it is as if it were hidden.
                person.click(*icon)
                window = until(5, "the window is back", main_window)[0]
                says_no()
                person.minimise(window)
                until(5, "it is minimised", lambda: not main_window())
                is_told(lambda: ask(APPS, "request_install", SHIPPED))
                person.click(*icon)
                says_no()

                # So it is after a Quit that failed while the person worked elsewhere, also when they have closed the window since. They read
                # first what became of their Quit.
                for closed in False, True:
                    with quit_failed_behind(DeafToAQuit(), person.minimise) as (window, there):
                        if closed:
                            person.close(window)
                            until(5, "the shell hears that it is hidden", lambda: os.path.exists(SESS + "/window-hidden"))
                        assert len(is_told(lambda: ask(APPS, "request_install", SHIPPED))) == 1, "the icon has its mark, and no message"
                        person.click(*icon)
                        sheet = quit_failed()
                        time.sleep(1)
                        assert not sheets("Install"), "the app's question beside it"
                    keep_open(sheet)
                    says_no()
                stop()   # the Quit has stopped the apps, and their tabs say so
                started_again()
                open_managers()

                # The panel goes, and with it what could say that somebody waits.
                show_probe()
                close_the_window()
                asked = ask_as_probe("prompt_secret")
                until(10, "the icon has its mark", marked, every=0.3)
            stage, text = probed("prompt_secret", asked)
            assert stage == "answer" and CLOSED in text, (stage, text)
            basecamp()
            until(5, "the window is back", main_window)

    with only(not WINDOWS, "the icon is Windows' own: a person looks at it"):
        @step("an icon in the desktop's panel: a click on it brings a hidden window back, and so does a double click; its Quit ends Basecamp")
        def _():
            with_window()
            stop()
            with person.place_for_icons() as icon:
                started_again()
                for times in (1, 2):
                    close_the_window()
                    person.click(*icon, times=times)
                    until(5, f"the window is back after {times} clicks", main_window)
                    time.sleep(2)
                    assert main_window(), f"the window came and went after {times} clicks"
                close_the_window()
                person.click(*icon, button=3)
                time.sleep(1)
                run("xdotool", "key", "--delay", "200", "Up", "Return", check=True)   # the menu's last line
                has_ended("Quit in the icon's menu")
            ended_in_order(started_again)

    @step("the shell heard intents_module's events")
    def _():
        log = shell_log()
        taken = re.search(r"basecamp_shell: subscribed to (\d+) of (\d+) Runtime Control events", log)
        assert taken, "the shell's own messages are not in the log"
        assert taken[1] == taken[2], taken[0]
        bad = [line for line in log.splitlines() if "subscribe_rc" in line or "no route to intents_module" in line]
        assert not bad, bad[:3]

    @step("everything ends, and nothing crashed")
    def _():
        stop()
        assert "ended unexpectedly" not in shell_log()

    with only(not WINDOWS, "it looks at the screen"):
        @step("the window crashes: App Manager's page is in the next one, and so is the open app where its view ran on")
        def _():
            started_again()
            show_probe()
            until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
            opened = lambda: shell_log().count(f'Successfully loaded UI app surface: "{PROBE_APP}"')
            before, process = opened(), shell_process()
            kill(process)
            until(60, "another process has the window", lambda: runs("basecamp_shell") and shell_process() not in (None, process), every=0.5)
            until(20, "the window", main_window)
            assert runs(PROBE), "the app's background part ended with the window"
            if not FORM_B:   # nobody has done anything in this window, so it comes in front
                until(60, "the app is open again", lambda: opened() > before)
                until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
            time.sleep(3)
            person.click(*APP_MANAGER)
            until(15, "App Manager's page", app_managers_page, every=0.5)
            if not FORM_B:   # there the views ended with the window
                person.click(*WORKSPACE)
                until(15, "the app's picture again", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
                asked = file_question()   # it is the app in front, and not only a picture
                person.close(until(5, "a dialog", file_dialogs)[0])
                assert file_answer(asked) == "CANCELLED"
                assert opened() == before + 1, "it is not open under the app's own name"
            stop()

    @step("an app that somebody starts by command while the window runs is the person's app: in one tab under its own name, behind what "
          "they have opened since, and it gets a file once they come to it")
    def _():
        started_again()
        show_probe()
        for module in (PROBE_VIEW, PROBE):
            must("module", "stop", module)
        stop()
        started_again()
        assert not runs(PROBE_VIEW) and not tabs(), (modules(), tabs())
        link("basecamp://app/app_manager_ui")
        if not WINDOWS:
            until(15, "App Manager's page", app_managers_page, every=0.5)
        must("module", "start", PROBE_VIEW)
        until(30, "its tab", tabs, every=0.5)
        time.sleep(2)
        if not WINDOWS:   # it looks at the screen
            assert app_managers_page(), "it took the place of the page that the person is on"
        show_probe()
        if not WINDOWS:
            until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
        gets_a_file()
        assert tabs() == [PROBE_APP]

    with only(not FORM_B, "the view is a part of the window's process there"):
        @step("an app that comes by itself, and that somebody stops while the window still opens it, is not started again, and the person "
              "reads nothing of it; their click opens it")
        def _():
            started_again()
            show_probe()

            def ended():
                return {m["state"] for m in modules().values() if m["module"] in (PROBE, PROBE_VIEW)} == {"unloaded"}
            person.press(main_window()[0], ["ctrl+w"])
            until(20, "the closed app has ended", ended, every=0.3)
            process, opens = shell_process(), f'Loading UI module: "{PROBE_APP}"'
            before, were = shell_log().count(opens), tabs()

            def a_little_further():   # in slices: the window is faster than who looks at its log
                os.kill(process, signal.SIGCONT)
                time.sleep(0.003)
                os.kill(process, signal.SIGSTOP)
                time.sleep(0.001)
                return shell_log().count(opens) > before
            must("module", "start", PROBE)
            start = threading.Thread(target=ctl, args=("module", "start", PROBE_VIEW))   # its answer may wait for the window
            start.start()
            try:
                until(60, "the window opens the app", a_little_further, every=0)
                assert tabs() == were, "the window was faster"
                for module in PROBE, PROBE_VIEW:
                    must("module", "stop", module)
            finally:
                os.kill(process, signal.SIGCONT)
            start.join()
            time.sleep(6)
            assert ended() and tabs() == were, ("the window has started it again", modules(), tabs())
            assert not person.find("Couldn.t Load App"), "a notice"
            show_probe()
            until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
            stop()

    for app_first in True, False:
        with only(not FORM_B, "no app comes back by itself there"):
            @step("after a power cut logosd brings the open app back with the window; that was no crash, and after the first one the app comes back too. "
                  + ("The app is there before the window has the list of apps" if app_first else "The window has the list of apps before the app is there"))
            def _():
                started_again()
                show_probe()
                until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
                opened = lambda: shell_log().count(f'Successfully loaded UI app surface: "{PROBE_APP}"')
                power_goes()
                start = threading.Thread(target=basecamp)
                start.start()
                held = set()
                try:   # else it is chance who is first
                    if app_first:
                        window = until(60, "the window's process", lambda: pids_of("lcn-qt-host"), every=0.05)[0]
                        until(30, "it has begun", lambda: "LcnCoreRuntime: NON-PRODUCTION" in shell_log(), every=0.01)
                        os.kill(window, signal.SIGSTOP)
                        held.add(window)
                        until(60, "logosd starts the app's view", lambda: f"Sandbox configured for plugin={PROBE_VIEW}" in shell_log())
                        time.sleep(2)
                    else:
                        def has_the_list():
                            for view in set(pids_of("lcn-qt-view-host")) - held:
                                os.kill(view, signal.SIGSTOP)
                                held.add(view)
                            return "the installed apps are read" in shell_log()
                        until(90, "the window has the list", has_the_list, every=0.02)
                finally:
                    for pid in held:
                        os.kill(pid, signal.SIGCONT)
                start.join()
                until(30, "the app is open again", lambda: opened() > 0)
                waited = re.search(rf"until the installed apps are read, these views wait: .*{PROBE_VIEW}", shell_log())
                assert bool(waited) == app_first, waited
                assert tabs() == [PROBE_APP]
                until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
                gets_a_file()
                back = opened()
                kill(shell_process())
                until(60, "the app comes back after the crash", lambda: opened() > back)
                assert not person.find("Apps Not Reopened")
                assert os.stat(SESS + "/apps-came-back").st_mode & 0o777 == 0o600, "others may read or write it"
                stop_after_crashes()

    with only(not FORM_B, "no app comes back by itself there"):
        @step("an open app that ends the window each time comes back once; then it is closed, the person is told, and can open it")
        def _():
            started_again()
            show_probe()
            until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
            opened = lambda: shell_log().count(f'Successfully loaded UI app surface: "{PROBE_APP}"')
            back = opened()
            kill(shell_process())
            until(60, "the app comes back", lambda: opened() > back)
            back = opened()
            kill(shell_process())
            notice = until(60, "it says that the apps are closed", lambda: person.find("Apps Not Reopened"), every=0.5)[0]
            until(20, "the app is closed, its background part too", lambda: not runs(PROBE_VIEW) and not runs(PROBE), every=0.3)
            time.sleep(5)
            assert opened() == back, "it came back again"
            person.close(notice)
            time.sleep(1)
            person.click(*APP_MANAGER)
            until(15, "App Manager's page", app_managers_page, every=0.5)
            show_probe()
            until(5, "the app's picture", lambda: person.look_for(PROBE_BLUE, 93, 40), every=0.5)
            gets_a_file()
            stop_after_crashes()

    with only(not FORM_B, "the view is a part of the window's process there, and has no program that could be away"):
        @step("App Manager's page that did not come: the person presses its button again, and it is there")
        def _():
            started_again()
            show_probe()
            must("module", "stop", "app_manager_ui_view")   # so that it is not open at the next start
            stop()
            basecamp()
            until(20, "the window", main_window)
            until(60, "the app that was open is there", tabs)   # else it needs the program too, or comes in front of the page later
            program = APP + "/bin/lcn-qt-view-host"
            os.rename(program, program + ".away")
            person.click(*APP_MANAGER)
            notice = until(45, "it says that the app did not open", lambda: person.find("Couldn.t Load App"), every=0.5)[0]
            os.rename(program + ".away", program)
            assert not app_managers_page()
            person.close(notice)
            time.sleep(1)
            person.click(*APP_MANAGER)
            until(20, "App Manager's page", app_managers_page, every=0.5)
            stop()

    with only(FORM_B, "the one before has it, with the mouse"):
        @step("App Manager's page that did not come: it is chosen again, and it is there")
        def _():
            started_again()
            must("module", "stop", "app_manager_ui_view")
            stop()
            basecamp()
            until(20, "the window", main_window)
            assert not runs("app_manager_ui_view"), modules()
            view = APP + "/share/logos-basecamp/builtins/app_manager_ui/app_manager_ui_view"
            os.rename(view, view + ".away")
            try:
                link("basecamp://app/app_manager_ui")
                notice = until(45, "it says that the app did not open", lambda: person.find("Couldn.t Load App"), every=0.5)[0]
            finally:
                os.rename(view + ".away", view)
            assert not runs("app_manager_ui_view"), modules()
            person.close(notice)
            time.sleep(1)
            link("basecamp://app/app_manager_ui")
            until(20, "App Manager's page", lambda: runs("app_manager_ui_view"), every=0.5)
            time.sleep(1)
            assert not person.find("Couldn.t Load App"), "a notice"
            stop()

    @step("a window that was hidden stays hidden when logosd starts it again after a crash, and a start brings it back")
    def _():
        started_again()
        close_the_window()
        process = shell_process()
        kill(process)
        until(60, "another process has the window", lambda: runs("basecamp_shell") and shell_process() not in (None, process), every=0.5)
        time.sleep(4)
        assert not main_window(), "the window came by itself"
        basecamp()
        until(5, "the window is back", main_window)
        stop_after_crashes()

    @step("a window that crashes at each start: logosd starts it no more after a number of times, and a click on Basecamp's icon does")
    def _():
        # The first window, and the eight that logosd starts after it, in three minutes. Where the views share the window's program it gives up
        # after five in a row that were not there for five seconds: so a first one that was there longer is one more.
        said, crashes = ("bootstrap_member shell used up max_group_restarts", (5, 6)) if FORM_B else ("restart attempts exhausted after 8 of 8", (9,))
        before, killed = shell_log().count(said), []
        gives_up = lambda: shell_log().count(said) > before
        started_again()

        def another_window():
            process = shell_process()
            return gives_up() or runs("basecamp_shell") and process not in (None, *killed) and process
        # It waits a minute before the last ones.
        while (window := until(100, lambda: f"a window after {len(killed)} crashes", another_window, every=0.5)) is not True:
            assert len(killed) < max(crashes), "logosd does not give up"
            killed.append(window)
            kill(window)
        assert len(killed) in crashes, f"after {len(killed)} crashes"
        time.sleep(5)
        assert not shell_process() and not main_window(), "a window after it has given up"
        anew = "shell settled; the group is not used up any more"
        cleared = shell_log().count(anew)
        basecamp()
        until(20, "the window is back", main_window)
        assert runs("basecamp_shell")
        open_managers()
        if FORM_B:   # two looks, five seconds apart
            until(30, "logosd counts anew", lambda: shell_log().count(anew) > cleared, every=0.5)
        killed.append(shell_process())
        kill(killed[-1])   # the click has begun a new series
        until(20, "the window comes back by itself", lambda: runs("basecamp_shell") and shell_process() not in (None, *killed) and main_window(), every=0.5)
        stop_after_crashes()

    with only(not WINDOWS, "Python has no AF_UNIX there, so nobody can change what logosd answers"):
        @step("a Quit before logosd's first answer: once it has failed the window takes the answer, and \"Try again\" ends Basecamp")
        def _():
            started_again()
            process = shell_process()
            words = "logosd has answered late", "did not end Basecamp at the Quit", "has taken logosd's first answer"
            before = [shell_log().count(w) for w in words]

            def said():
                return [shell_log().count(w) - n for w, n in zip(words, before)]
            with LateAndDeafToAQuit() as logosd:
                kill(process)   # logosd starts the window again, and the new one hears nothing from it
                until(5, "the window goes", lambda: not main_window(), every=0.02)   # by its number nobody can tell: the next one gets the same
                until(60, "another window", main_window, every=0.5)
                person.press(main_window()[0], ["ctrl+q"])
                time.sleep(1)
                logosd.hears.set()
                until(20, "the late answer", lambda: said()[0] == 1)
                time.sleep(1)
                assert said() == [1, 0, 0], said()
                sheet = quit_failed()
                # Here nobody closed the window, and Basecamp is still the program in front.
                until(5, "the sheet has the keys", lambda: person.is_in_front(sheet))
                until(5, "the window takes the answer", lambda: said() == [1, 1, 1])
            time.sleep(1)   # it takes no yes in its first half second
            person.press(sheet, ["shift+Tab", "space"])
            has_ended("\"Try again\"")
            ended_in_order(started_again)
            stop()

    with only(WINDOWS, "no other system has such a limit"):
        @step("Basecamp has not used up the 16 precise timers that Windows gives a process: a sheet's wait before a yes needs one")
        def _():
            look_for_refused_timers()
            assert not refused_timers, sorted(refused_timers)


def main():
    os.makedirs(WORK, exist_ok=True)
    global person
    person = OnWindows() if WINDOWS else OnXServer()
    try:
        test()
    finally:
        if any(not ok for _, ok in results) or not results:
            print_log("the session's logs")
        if os.path.exists(CONFIG):
            ctl("daemon", "stop", "--wait", timeout=60)
        person.end()
    failed = [name for name, ok in results if not ok]
    print(f"{len(results) - len(failed)} of {len(results)} steps passed, {len(left_out)} left out" + (":" if left_out else ""))
    for name, why in left_out:
        print(f"   left out: {name}: {why}")
    for name in failed:
        print("FAILED:", name)
    return 1 if failed or not results else 0


if __name__ == "__main__":
    sys.exit(main())
