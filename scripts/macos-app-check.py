#!/usr/bin/env python3
"""macos-app-check.py [--as-a-person] <app.tar.gz> <work folder>: the packed macOS app on this Mac. Exits 1 if a step fails.

The archive is the one that a release publishes. Its counterpart for the AppImage is linux-floor-check.sh. Best on a Mac without Nix: with
Nix there, a program that looks for something in the Nix store finds it.

  --as-a-person   with `open`, windows and links, and with the account's own folders. Only on a machine that is thrown away: CI's job
                  `macos-start`. Without it nothing shows on the screen, `open` is not used, and the home folder is one of this run.

  1. The archive unpacks into a new folder. The app's signature holds, and no program or library in it names the Nix store. From then on
     the app cannot be written, as a person's copy often cannot.
  2. It starts, without any argument.
  3. logosd says that the shell is ready, the app's own lcn-qt-host runs, and it has a window (--as-a-person).
  4. A link opens the Package Manager: its view is ready, and there is one logosd.
  5. `logosctl daemon stop --wait` ends it, and no process of the app is left.
  6. 2, 3 and 5 again, with the same folders.
  7. It downloads, and only from a server that it may trust: download-check.py. That needs the network.
  8. A link while nothing runs: 3, 4 and 5 (--as-a-person).
  9. The signature still holds, and none of its processes crashed.

A process is this check's own when the kernel says that its program lies in this run's folder; `ps` shows only the name that it was started
with. Whatever is left at the end is ended, each one said, and also when the check itself is stopped. If one stays even so, that is a failed
step. <work folder>/logs keeps the logs of each start.
"""
import ctypes
import fcntl
import json
import os
import pathlib
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import time

LINK, VIEW = "basecamp://app/package_manager_ui", "package_manager_ui_view"
STARTS, OPENS, STOPS = 180, 60, 90   # seconds. The first start makes keys, and macOS looks at each new program
REGISTER = "/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"
WINDOWS = """ObjC.import('CoreGraphics');
function run(argv) {
  const all = ObjC.deepUnwrap(ObjC.castRefToObject($.CGWindowListCopyWindowInfo($.kCGWindowListOptionOnScreenOnly, 0)));
  return String(all.filter(w => String(w.kCGWindowOwnerPID) === argv[0] && w.kCGWindowLayer === 0).length);
}"""
KERNEL = ctypes.CDLL("/usr/lib/libproc.dylib")


def program(pid):
    """The file that a process runs, as the kernel knows it; empty when it is gone or not ours to see."""
    path = ctypes.create_string_buffer(4096)
    return os.fsdecode(path.value) if KERNEL.proc_pidpath(pid, path, 4096) > 0 else ""


def as_the_kernel_says(folder):
    """The folder's name with the letters that the disk has, as in `program`. Python's realpath keeps them as they were typed."""
    opened = os.open(folder, os.O_RDONLY)
    try:
        return pathlib.Path(os.fsdecode(fcntl.fcntl(opened, fcntl.F_GETPATH, bytes(1024)).split(b"\0")[0]))
    finally:
        os.close(opened)


def said(command, seconds=60, **how):
    """What a command says, and its exit code; -1 when it did not end in time."""
    try:
        done = subprocess.run([str(c) for c in command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                              timeout=seconds, **how)
        return done.returncode, done.stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as late:
        return -1, (late.stdout or b"").decode("utf-8", "replace") + f"\n(not ended after {seconds} s)"


class Check:
    def __init__(self, archive, work, person):
        self.archive, self.person, self.begin = archive, person, time.time()
        self.logs, self.failed, self.step, self.seen = work / "logs", False, "1", {}
        self.root = as_the_kernel_says(tempfile.mkdtemp(prefix="", dir=work))
        if work not in self.root.parents:
            sys.exit(f"macos-app-check: {self.root} is not in {work}")
        self.home = pathlib.Path.home() if person else self.root
        self.session = self.home / ".local/state/logos-basecamp/session"
        self.folders = [self.home / ".local/state/logos-basecamp", self.home / ".local/share/logos-basecamp"]
        self.env = {"HOME": str(self.home), "PATH": "/usr/bin:/bin", "LANG": "en_US.UTF-8", "TMPDIR": os.environ.get("TMPDIR", "/tmp")}
        self.contents, self.app = None, None

    def say(self, good, what, *lines):
        print(("PASS " if good else "FAIL ") + f"{self.step}. {what}", *("  " + line[:220] for line in lines), sep="\n", flush=True)
        self.failed |= not good
        return good

    # ── the processes ───────────────────────────────────────────────────────

    def ours(self):
        many = KERNEL.proc_listallpids(None, 0) + 64
        ids = (ctypes.c_int * many)()
        found = {}
        for pid in ids[:max(0, KERNEL.proc_listallpids(ids, ctypes.sizeof(ids)))]:
            path = program(pid)
            if path.startswith(f"{self.root}/"):
                found[pid] = path
        self.seen.update(found)
        return found

    def of(self, name):
        return [pid for pid, path in self.ours().items() if path.rsplit("/", 1)[1] == name]

    def names(self, processes):
        return [f"{pid} {path[len(str(self.root)) + 1:]}" for pid, path in processes.items()]

    def nothing_left(self, seconds):
        until = time.time() + seconds
        while self.ours() and time.time() < until:
            time.sleep(0.3)
        return not self.ours()

    def end_all(self):
        for how in (signal.SIGTERM, signal.SIGKILL):
            for pid, path in self.ours().items():
                if program(pid) == path:   # it may have ended since, and its number may be another program's
                    print(f"  ends {pid} {path[len(str(self.root)) + 1:]} ({how.name})", flush=True)
                    try:
                        os.kill(pid, how)
                    except ProcessLookupError:
                        pass
            if self.nothing_left(8):
                return
        self.say(False, "processes of this run cannot be ended", *self.names(self.ours()))

    def watch(self):
        """Notes each process of ours while a start or an end goes on: a crash report names no path, only the number."""
        while True:
            self.ours()
            time.sleep(0.5)

    # ── the session ─────────────────────────────────────────────────────────

    def ctl(self, *arguments, seconds=20):
        return said([self.contents / "MacOS/logosctl", "--session-dir", self.session, *arguments], seconds, env=self.env)

    def states(self):
        code, text = self.ctl("--json", "module", "list")
        try:
            return {m["module"]: m["state"] for m in json.loads(text)["result"]["modules"]} if code == 0 else {}
        except (ValueError, KeyError, TypeError):
            return {}

    def errors(self):
        """What the logs say, for a red step."""
        lines = []
        for log in sorted((self.session / "logs").glob("*.log")):
            text = log.read_text("utf-8", "replace").splitlines()
            wanted = [x for x in text if any(w in x for w in ("rror", "ended", "refused", "not found", "platform plugin", "image not"))]
            lines += [f"{log.name}: {x}" for x in (wanted or text)[-6:]]
        return lines + self.names(self.ours())

    def keep_logs(self, name):
        if (self.session / "logs").is_dir():
            shutil.copytree(self.session / "logs", self.logs / name, dirs_exist_ok=True)

    # ── the steps ───────────────────────────────────────────────────────────

    def unpack(self):
        code, text = said(["/usr/bin/tar", "-xzf", self.archive, "-C", self.root], 600)
        apps = list(self.root.glob("*.app"))
        if code or len(apps) != 1:
            return self.say(False, f"the archive holds {len(apps)} apps", text)
        self.app, self.contents = apps[0], apps[0] / "Contents"
        self.signature()
        machine, asks = [], []
        for path in self.app.rglob("*"):
            if path.is_file() and not path.is_symlink():
                with path.open("rb") as file:
                    head = file.read(256)
                if head[:4] == b"\xcf\xfa\xed\xfe":
                    machine.append(path)
                elif head[:2] == b"#!" and b"/nix/store" in head.split(b"\n")[0]:
                    asks.append(f"{path.relative_to(self.app)}: {head.splitlines()[0].decode()}")
        for i in range(0, len(machine), 40):
            code, text = said(["/usr/bin/otool", "-l", *machine[i:i + 40]], 120)
            if code:
                asks.append(text.strip()[-200:])
            of = ""
            for line in text.splitlines():
                if line.endswith(":") and line.startswith("/"):
                    of = os.path.relpath(line[:-1], self.app)
                elif "/nix/store" in line and line.split()[0] in ("name", "path"):
                    asks.append(f"{of}: {line.strip()}")
        self.say(machine and not asks, f"{len(machine)} programs and libraries, {len(asks)} names of the Nix store", *asks[:20])
        self.writable(False)
        return True

    def signature(self):
        code, text = said(["/usr/bin/codesign", "--verify", "--deep", "--strict", self.app], 300)
        return self.say(code == 0, "the signature holds", *([] if code == 0 else text.strip().splitlines()[:8]))

    def writable(self, yes):
        for folder, _, files in os.walk(self.app, topdown=not yes):
            for path in [folder] + [os.path.join(folder, f) for f in files]:
                if not os.path.islink(path):
                    mode = stat.S_IMODE(os.stat(path).st_mode)
                    os.chmod(path, mode | stat.S_IWUSR if yes else mode & ~0o222)

    def start(self, name, link=None, anew=True):
        """`anew`: nothing runs yet. A person's start, or the app's own program without a screen."""
        if self.person:
            command = ["/usr/bin/open", *(["-n", self.app] if not link else ["-a", self.app, link] if not anew else [link])]
            return said(command, 60)
        with (self.logs / f"{name}.txt").open("wb") as out:
            started = subprocess.Popen([str(self.contents / "MacOS/LogosBasecamp"), *([link] if link else [])], stdin=subprocess.DEVNULL,
                                       stdout=out, stderr=out, env={**self.env, "QT_QPA_PLATFORM": "offscreen"}, start_new_session=True)
            try:
                code = started.wait(STARTS)
            except subprocess.TimeoutExpired:
                code = -1
        return code, (self.logs / f"{name}.txt").read_text("utf-8", "replace")

    def runs(self, name, link=None):
        """Steps 2 and 3: the start, and what has to be there then."""
        clicked = time.time()
        code, text = self.start(name, link)
        if not self.say(code == 0, "it starts" + (" by a link" if link else ""), *([] if code == 0 else text.strip().splitlines()[-4:] + self.errors())):
            return False
        ready = window = False
        while time.time() < clicked + STARTS and not (ready and window) and not (self.session / "logs/launcher-error.log").exists():
            ready = ready or self.states().get("basecamp_shell") == "ready"
            window = not self.person or any(said(["/usr/bin/osascript", "-l", "JavaScript", "-e", WINDOWS, pid])[1].strip() not in ("", "0")
                                            for pid in self.of("lcn-qt-host"))
            time.sleep(0.5)
        hosts = self.of("lcn-qt-host")
        took = f"after {time.time() - clicked:.0f} s"
        self.step = "3" if self.step == "2" else self.step
        return self.say(ready and window and hosts, f"the shell {'is' if ready else 'is not'} ready, "
                        + ("without a screen" if not self.person else "its window is there" if window else "it has NO window")
                        + f", {len(hosts)} lcn-qt-host, {took}", *([] if ready and window and hosts else self.errors()))

    def opens(self, name, link):
        """Step 4. With `link` None the start itself had it."""
        before = self.states().get(VIEW)
        launchers = set(self.of("LogosBasecamp.bin"))
        if link and before == "ready":
            return self.say(False, "the view ran before the link")
        code, text = self.start(name, link, anew=False) if link else (0, "")
        until, state, more = time.time() + OPENS, before, set()
        while time.time() < until and state != "ready":
            state = self.states().get(VIEW)
            more |= set(self.of("LogosBasecamp.bin")) - launchers
            time.sleep(0.3)
        time.sleep(3)   # a view that ends as soon as its window has the keyboard ends in the first second
        state = self.states().get(VIEW)
        daemons = self.of("logosd")
        way = "" if not (link and self.person) else ", by a new start of the program" if more else ", by the running window"
        return self.say(code == 0 and state == "ready" and len(daemons) == 1, f"a link opens the Package Manager{way}: its view is {state}, "
                        f"{len(daemons)} logosd", *([] if code == 0 and state == "ready" else text.strip().splitlines()[-4:] + self.errors()))

    def ends(self, name, started):
        """Step 5; after a start that failed, only its logs and what it left."""
        if not started:
            self.keep_logs(name)
            return self.end_all()
        code, text = self.ctl("daemon", "stop", "--wait", seconds=STOPS)
        gone = self.nothing_left(10)
        self.say(code == 0 and gone, "it ends, and no process is left" if gone else "processes are left",
                        *([] if code == 0 else text.strip().splitlines()[-4:]), *self.names(self.ours()))
        self.keep_logs(name)
        self.end_all()

    def downloads(self):
        """Step 7, without a screen: how a program is started changes nothing for the module that downloads."""
        code, text = said([sys.executable, pathlib.Path(__file__).with_name("download-check.py"), self.contents / "MacOS/logosctl", self.session,
                           self.logs / "download", self.contents / "MacOS/LogosBasecamp"], 900, env={**self.env, "QT_QPA_PLATFORM": "offscreen"})
        gone = self.nothing_left(10)
        self.say(code == 0 and gone, "it downloads" + ("" if gone else ", but processes are left"), *text.strip().splitlines(),
                 *([] if code == 0 else self.errors()), *self.names(self.ours()))
        self.keep_logs("download")
        self.end_all()

    def crashes(self):
        time.sleep(10)   # a report comes some seconds after its crash
        mine = {path.rsplit("/", 1)[1] for path in list(self.seen.values())}
        found = []
        for report in pathlib.Path("~/Library/Logs/DiagnosticReports").expanduser().glob("*.ips"):
            try:
                if report.stat().st_mtime < self.begin:
                    continue
                body = json.loads(report.read_text("utf-8", "replace").split("\n", 1)[1])
            except (OSError, ValueError, IndexError):
                continue
            # One that lived under half a second was never noted, but what started it was.
            if {body.get("pid"), body.get("parentPid")} & set(self.seen) or (self.person and body.get("procName") in mine):
                found.append(f"{report.name}: {body.get('exception', {}).get('type')} {body.get('termination', {}).get('indicator', '')}")
                shutil.copy(report, self.logs)
        return self.say(not found, f"{len(found)} of its processes crashed", *found)

    def forgotten(self):
        """macOS must not keep an app of this run as the one for basecamp: links."""
        if f"{self.root}/" in said([REGISTER, "-dump"], 120)[1]:
            print(f"  macOS knew this run's app; taken out: exit {said([REGISTER, '-u', self.app])[0]}")
            self.say(f"{self.root}/" not in said([REGISTER, "-dump"], 120)[1], "macOS no longer knows this run's app")

    def run(self):
        threading.Thread(target=self.watch, daemon=True).start()
        if not self.unpack():
            return
        self.step = "2"
        runs = self.runs("first")
        if runs:
            self.step = "4"
            self.opens("link", LINK)
        self.step = "5"
        self.ends("first", runs)
        if runs:
            self.step = "6"
            self.ends("second", self.runs("second"))
            self.step = "7"
            self.downloads()
        if runs and self.person:
            self.step = "8"
            runs = self.runs("by-a-link", LINK)
            if runs:
                self.opens("by-a-link", None)
            self.ends("by-a-link", runs)
        self.step = "9"
        self.signature()
        self.crashes()

    def leave(self):
        self.end_all()
        if self.app:
            self.writable(True)
        if not self.person:
            self.forgotten()
        shutil.rmtree(self.root, ignore_errors=True)


def main(arguments):
    person = arguments[:1] == ["--as-a-person"]
    arguments = arguments[person:]
    if len(arguments) != 2 or sys.platform != "darwin":
        print(__doc__)
        return 64
    archive, work = pathlib.Path(arguments[0]).resolve(strict=True), pathlib.Path(arguments[1])
    if person and os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted":
        sys.exit("macos-app-check: --as-a-person uses this account's own folders and its screen; only on a machine that is thrown away")
    (work / "logs").mkdir(parents=True, exist_ok=True)
    for how in (signal.SIGTERM, signal.SIGHUP):   # as with Ctrl+C, nothing stays behind
        signal.signal(how, lambda number, _: sys.exit(128 + number))
    check = Check(archive, as_the_kernel_says(work), person)
    try:
        there = [str(folder) for folder in check.folders if folder.exists()]
        socket = check.session / "run/ep/00000000/logos_.sock"   # the shortest that core makes there
        if there:
            sys.exit(f"macos-app-check: somebody's Basecamp is here: {', '.join(there)}")
        if len(os.fsencode(socket)) > 103:
            sys.exit(f"macos-app-check: a socket's path may have 103 bytes on macOS; {socket} has {len(os.fsencode(socket))}. A shorter work folder, please")
        print(f"== macOS {said(['/usr/bin/sw_vers', '-productVersion'])[1].strip()}; {archive.name}; "
              + ("as a person starts it" if person else "without a screen")
              + ("; this Mac has Nix, so step 1 alone sees what asks for the Nix store" if os.path.isdir("/nix/store") else ""), flush=True)
        check.run()
    finally:
        check.leave()
    print("macos-app-check: " + ("FAILED" if check.failed else "all passed"))
    return int(check.failed)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
