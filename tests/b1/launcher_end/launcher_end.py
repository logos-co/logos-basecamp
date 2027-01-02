"""How a start of Basecamp ends, by Ctrl+C or by a failure: the logosd that it began goes with it, and only
that one. Run by nix/launcher-end-test.nix; on macOS by hand, since its build sandbox has no `ps`.

    python3 -I launcher_end.py <Basecamp package> <work directory>

Every step is tried, also after one that failed; the exit code is 1 when any did."""

import contextlib
import fcntl
import glob
import os
import random
import re
import select
import shutil
import signal
import subprocess
import sys
import time

PACKAGE, WORK = (os.path.abspath(a) for a in sys.argv[1:3])
APP, USER = (os.path.join(WORK, d) for d in ("app", "user"))
CTL, SHELL_HOST = (f"{APP}/bin/{p}" for p in ("logosctl", "lcn-qt-host"))
HELD = os.path.join(WORK, "held")   # there once a held command waits
LAUNCHER_LOG = os.path.join(WORK, "launcher.log")

env = {k: v for k, v in os.environ.items()
       if k not in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORMTHEME", "DISPLAY", "WAYLAND_DISPLAY", "APPIMAGE")}
env.update(HOME=os.path.join(WORK, "home"), QT_QPA_PLATFORM="offscreen", LOGOS_NO_SCHEME_REGISTER="1",
           XDG_RUNTIME_DIR=os.path.join(WORK, "run"))
results = []
left_out = []   # the steps that are not for this system or this package, each with the reason
why_not = []    # the reasons of the blocks that one is in

# logosctl, as the launcher runs it: a command that has the word of HOLD waits HOLD_S first, one that has
# the word of AFTER waits when it is done, one that has the word of REFUSE fails, and one that has the word of ENDED says what logosctl
# says of a start that a stop ended. With DEAF, the one that waits first takes no notice of SIGTERM. One process, as the real one is.
WRAPPER = """#!{python} -IS
import os, signal, sys, time
if os.environ.get("HOLD") in sys.argv:
    if "DEAF" in os.environ:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
    open({held!r}, "w").close()
    time.sleep(float(os.environ["HOLD_S"]))
if os.environ.get("AFTER") in sys.argv:
    os.spawnv(os.P_WAIT, {real!r}, [{real!r}] + sys.argv[1:])
    open({held!r}, "w").close()
    time.sleep(60)
if os.environ.get("REFUSE") in sys.argv:
    sys.exit("refused by the test")
if os.environ.get("ENDED") in sys.argv:
    print("basecamp_shell: unloaded: a stop ended this start", file=sys.stderr)
    sys.exit(4)
os.execv({real!r}, [{real!r}] + sys.argv[1:])
"""


def processes():
    """{pid: (parent, command)} of what runs; what has ended and waits for its parent is left out."""
    out = subprocess.run(["ps", "-axo", "pid=,ppid=,stat=,command="], capture_output=True, text=True, check=True).stdout
    rows = (line.split(None, 3) for line in out.splitlines())
    return {int(r[0]): (int(r[1]), r[3]) for r in rows if len(r) == 4 and not r[2].startswith("Z")}


def tree(of, ps):
    found = [of]
    for pid in found:
        found += [p for p, (parent, _) in ps.items() if parent == pid]
    return found


def until(seconds, what, look, every=0.05):
    end = time.monotonic() + seconds
    while not (got := look()):
        assert time.monotonic() < end, f"not in {seconds:g} s: {what}"
        time.sleep(every)
    return got


class Session:
    def __init__(self, name):
        self.dir = os.path.join(WORK, name)
        self.app = APP   # the package that the next start is of
        self.seen = {}

    def ctl(self, *args, check=True):
        r = subprocess.run([CTL + ".real", "--session-dir", self.dir, *args], env=env, stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, timeout=120)
        assert r.returncode == 0 or not check, f"logosctl {args}: {r.returncode}: {(r.stdout + r.stderr)[:500]}"
        self.told = r.stdout
        return r.returncode

    def ctl_out(self, *args):
        self.ctl(*args)
        return self.told

    def daemons(self):
        """This session's logosd processes; what they started is remembered for `nothing_left`."""
        ps = processes()
        found = [p for p, (_, c) in ps.items() if "/logosd " in c
                 and self.dir in re.findall(r"--session-dir[ =](\S+)", c + " ")]
        for d in found:
            self.seen.update((p, ps[p][1]) for p in tree(d, ps))
        return found

    def daemon(self):
        """The one logosd, once it writes its log."""
        until(20, "logosd starts", lambda: self.daemons() and any(map(os.path.getsize, self.logs())), every=0.01)
        return self.daemons()[0]

    def logs(self):
        """What logosd wrote: `logosd.log` once it answers, and before that a file of the start's own."""
        return sorted(glob.glob(self.dir + "/logs/logosd*.log"))

    def log(self):
        with open(self.dir + "/logs/logosd.log", errors="replace") as f:
            return f.read()

    def tell_logs(self):
        """The end of what a failed step's start has written: nobody can read these files once the check is over."""
        for file in [self.dir + "/logs/launcher.log", *self.logs()]:
            with contextlib.suppress(FileNotFoundError), open(file, errors="replace") as f:
                lines = f.read().splitlines()[-300:]
                print(f"   -- {os.path.basename(file)}, its last {len(lines)} lines", *(line[:400] for line in lines), sep="\n   | ")

    def nothing_left(self):
        def left():
            ps = processes()
            return {p: c for p, (_, c) in ps.items() if self.seen.get(p) == c or (self.dir + " ") in c + " "}
        try:
            until(5, "", lambda: not left())
        except AssertionError:
            raise AssertionError(f"left over: {left()}") from None
        assert self.ctl("status", check=False) != 0, "a logosd answers"

    def killed(self, start):
        """The launcher and all that it started end at once, as a crash or a power cut does it."""
        pids = {start.process.pid} | {p for p, (_, c) in processes().items() if self.dir + " " in c + " "}
        for pid in pids:
            with contextlib.suppress(ProcessLookupError):
                os.kill(pid, signal.SIGKILL)
        # By number: on Linux a process that ends has no arguments any more while it still holds the session's lock.
        until(10, "what was killed is gone", lambda: not pids & processes().keys())
        until(10, "nothing runs", lambda: not self.daemons())

    def start(self, **more):
        return Start(self, more)

    def start_with(self, *args):
        return Start(self, {}, *args)

    def starts(self):
        """A whole start, then a stop: the session is usable."""
        with self.start() as s:
            assert s.exit(90) == 0, s.said()
            assert len(self.daemons()) == 1
        self.ctl("daemon", "stop", "--wait")
        self.nothing_left()


class Start:
    """The launcher in a process group of its own, as a terminal's job."""

    def __init__(self, session, more, *args, pass_fds=(), ignored=()):
        with contextlib.suppress(FileNotFoundError):
            os.remove(HELD)
        self.log = open(LAUNCHER_LOG, "w+")

        def as_from_a_terminal():
            for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT):
                signal.signal(s, signal.SIG_DFL)
            for s in ignored:
                signal.signal(s, signal.SIG_IGN)
        self.process = subprocess.Popen(
            [session.app + "/bin/LogosBasecamp", "--session-dir", session.dir, "--user-dir", USER, "--development-trust", *args],
            env={**env, **{k: str(v) for k, v in more.items()}}, stdin=subprocess.DEVNULL, stdout=self.log, stderr=self.log,
            start_new_session=True, preexec_fn=as_from_a_terminal, pass_fds=pass_fds)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()

    def ctrl_c(self):
        os.killpg(self.process.pid, signal.SIGINT)

    def held(self):
        until(60, "the held command", lambda: os.path.exists(HELD))

    def exit(self, seconds):
        start = time.monotonic()
        try:
            code = self.process.wait(seconds)
        except subprocess.TimeoutExpired:
            raise AssertionError(f"the launcher still runs after {seconds} s: {self.said()}") from None
        print(f"   exit {code} after {time.monotonic() - start:.2f} s: {self.said()[-300:]}")
        return code

    def said(self):
        return open(LAUNCHER_LOG).read().strip().replace("\n", " | ")


@contextlib.contextmanager
def only(here, why):
    """The steps of this block are for some systems or some packages. Elsewhere each says that it is left out, and why."""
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
        session = Session(f"s{len(results)}")
        try:
            f(session)
            ok = True
        except Exception as e:   # noqa: BLE001 - every step is tried
            ok = False
            print(f"   {type(e).__name__}: {e}")
            session.tell_logs()
        for pid in session.daemons():   # of a step that failed
            os.kill(pid, signal.SIGKILL)
        results.append((name, ok))
        print("   ok" if ok else "   FAILED", flush=True)
    return wrap


@contextlib.contextmanager
def no_shell_host():
    os.rename(SHELL_HOST, SHELL_HOST + ".away")
    with open(SHELL_HOST, "w") as f:
        f.write("#!/bin/sh\nexit 127\n")
    os.chmod(SHELL_HOST, 0o755)
    try:
        yield
    finally:
        os.replace(SHELL_HOST + ".away", SHELL_HOST)


def window_into(app, file):
    """The launcher's window writes its message into `file`. Returns what a start needs in its environment for that;
    nothing but on Linux, since macOS and Windows have a window of their own."""
    if sys.platform != "linux":
        return {}
    notice = app + "/bin/basecamp-notice"
    os.remove(notice)
    with open(notice, "w") as f:
        f.write(f'#!/bin/sh\n{{ echo "$1"; cat; }} > {file}\n')
    os.chmod(notice, 0o755)
    return {"QT_QPA_PLATFORM": "", "DISPLAY": ":0"}


def test():
    @step("logosd and its programs killed at some moment, then a start: ten times")
    def _(session):
        for _ in range(10):
            with session.start() as s:
                until(20, "logosd starts", session.daemons, every=0.01)
                time.sleep(random.uniform(0, 3))
                session.killed(s)
            with session.start() as s:
                assert s.exit(90) == 0, s.said()
            session.killed(s)
        session.starts()

    @step("Ctrl+C while logosd starts, once and twice; then the session starts")
    def _(session):
        for wait, times in ((0, 1), (0.05, 2), (0.15, 1), (0.3, 2)):   # it takes about a second
            with session.start() as s:
                pid = session.daemon()
                time.sleep(wait)
                for _ in range(times):
                    s.ctrl_c()
                    time.sleep(0.02)
                assert s.exit(30) == 130, s.said()
                assert pid not in processes()
            session.nothing_left()
        session.starts()

    @step("Ctrl+C while the session is made: it is made whole, and starts the next time")
    def _(session):
        with session.start(HOLD="init", HOLD_S=2) as s:
            s.held()
            s.ctrl_c()
            assert s.exit(30) == 130, s.said()
        assert not session.daemons()
        session.starts()

    for name, number in (("Ctrl+C", signal.SIGINT), ("SIGTERM", signal.SIGTERM), ("a closed terminal", signal.SIGHUP)):
        @step(f"{name} while the window is waited for")
        def _(session, number=number):
            with session.start(HOLD="wait_window", HOLD_S=60) as s:
                s.held()
                session.daemon()
                os.kill(s.process.pid, number)
                if number == signal.SIGHUP:   # one from the shell for its jobs, one from the system as the shell ends
                    time.sleep(0.02)
                    os.kill(s.process.pid, number)
                assert s.exit(30) == 128 + number, s.said()
            told = [line for line in session.log().splitlines() if "SIGTERM" in line]
            assert len(told) == 1, told   # a second one would cut the modules' preparation short
            session.nothing_left()

    @step("started with SIGCHLD ignored, as some programs leave it")
    def _(session):
        with Start(session, {}, ignored=(signal.SIGCHLD,)) as s:
            assert s.exit(90) == 0, s.said()
        assert len(session.daemons()) == 1, "it says that it started, and nothing runs"
        pid = session.daemons()[0]
        with contextlib.suppress(FileNotFoundError):   # Linux alone tells it
            ignores = int(re.search(r"SigIgn:\s*(\w+)", open(f"/proc/{pid}/status").read())[1], 16)
            assert not ignores >> (signal.SIGCHLD - 1) & 1, f"logosd ignores SIGCHLD: {ignores:x}"
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a session in use, by a logosd that is just starting or ending: the start waits, up to its limit")
    def _(session):
        session.starts()
        before = session.log()
        with open(session.dir + "/lock", "r+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with Start(session, {}, "--timeout-ms", "8000") as s:
                assert s.exit(30) == 1 and "the session is in use" in s.said(), s.said()
            assert session.log() == before, "the log of the one that runs is gone"
            with session.start() as s:
                time.sleep(7)
                assert s.process.poll() is None, s.said()
                fcntl.flock(lock, fcntl.LOCK_UN)
                assert s.exit(60) == 0, s.said()
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("stopped as soon as the window is there, six times: it still opens")
    def _(session):
        # Where the views share one process, logosd may not take such an end for a crash of the shell (G1462): after five
        # it would not start it again. It does not see each of them as one, so its count is looked at too.
        groups = session.dir + "/state/host-groups.cbor"
        for number in range(1, 8):
            session.starts()
            if os.path.exists(groups):
                with open(groups, "rb") as f:
                    counted = f.read().partition(b"bootstrap_crashes")[2][:1]
                assert counted == b"\0", f"after stop {number} the count of crashes is {counted.hex() or 'not there'}"

    @step("a shell that cannot start")
    def _(session):
        with no_shell_host(), session.start() as s:
            session.daemon()
            assert s.exit(60) == 1 and "error state" in s.said(), s.said()
        session.nothing_left()

    @step("a window that does not come")
    def _(session):
        with session.start(REFUSE="wait_window") as s:
            session.daemon()
            assert s.exit(60) == 1 and "refused by the test" in s.said(), s.said()
        session.nothing_left()

    @step("a logosd that ends at once: its last words come soon")
    def _(session):
        session.starts()
        with open(session.dir + "/trust.cbor", "wb") as f:
            f.write(b"\xa0")
        with session.start() as s:
            assert s.exit(15) == 1 and "logosd ended (exit status" in s.said() and "error" in s.said(), s.said()
            assert "/logs/logosd-starting.log" in s.said() and os.path.getsize(session.dir + "/logs/logosd-starting.log")
        session.nothing_left()

    @step("an error that nothing expected is told, in the window and in the session's log too")
    def _(session):
        session.starts()
        store, shown = session.dir + "/state/store", os.path.join(WORK, "shown")
        more = window_into(APP, shown)
        os.chmod(store, 0)   # whether a file is there cannot be asked then
        try:
            with session.start(**more) as s:
                assert s.exit(30) == 1 and "an unexpected error ended the start: " in s.said(), s.said()
        finally:
            os.chmod(store, 0o700)
        with open(session.dir + "/logs/launcher.log") as f:
            told = f.read().splitlines()[-1].split(" ", 1)[1]
        assert told.startswith("an unexpected error ended the start: ") and told in s.said(), told
        if more:
            assert open(shown).read() == f"Logos Basecamp could not start\n{told}", open(shown).read()
        session.starts()

    @step("a link that cannot be delivered takes no window away")
    def _(session):
        with Start(session, {"REFUSE": "open_link"}, "--uri", "basecamp://app/package_manager_ui") as s:
            assert s.exit(90) == 1 and "failed to deliver" in s.said(), s.said()
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")

    @step("a shell that was stopped by command when logosd ended: the next start brings its window up")
    def _(session):
        session.starts()
        session.ctl("daemon", "start", "--wait-ready")
        session.ctl("module", "stop", "basecamp_shell", "--instance", "shell")
        session.ctl("daemon", "stop", "--wait")
        session.starts()

    @step("a logosd that ran before stays")
    def _(session):
        session.starts()
        session.ctl("daemon", "start", "--wait-ready")
        pids = session.daemons()
        with session.start(HOLD="wait_window", HOLD_S=60) as s:
            s.held()
            s.ctrl_c()
            assert s.exit(30) == 130, s.said()
        with session.start(REFUSE="wait_window") as s:
            assert s.exit(60) == 1, s.said()
        assert session.daemons() == pids and len(pids) == 1, (pids, session.daemons())
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("two starts at once: the one whose logosd was refused ends, and the other's stays")
    def _(session):
        with session.start(APPIMAGE="stay", HOLD="wait_window", HOLD_S=6) as first:
            pid = session.daemon()
            first.held()
            log = session.log()
            for held, code in ((60, 130), (0, 0)):   # REFUSE: it takes nobody for running, and begins its own
                with session.start(REFUSE="status", APPIMAGE="stay", HOLD="wait_window", HOLD_S=held) as second:
                    second.held()
                    if held:
                        second.ctrl_c()
                    assert second.exit(60) == code, second.said()
                assert session.daemons() == [pid], (pid, session.daemons())
                assert session.log().startswith(log), "the second start emptied the log"
                assert session.logs() == [session.dir + "/logs/logosd.log"], session.logs()
            assert first.process.poll() is None
            time.sleep(6)
            first.ctrl_c()
            assert first.exit(30) == 0
        session.nothing_left()

    @step("an AppImage stays while its session runs, and Ctrl+C ends both")
    def _(session):
        with session.start(APPIMAGE="stay") as s:
            session.daemon()
            until(60, "the window", lambda: session.ctl("module", "wait", "basecamp_shell", "--instance", "shell",
                                                        "--state", "ready", check=False) == 0)
            time.sleep(2)
            session.daemons()
            assert s.process.poll() is None, s.said()
            s.ctrl_c()
            assert s.exit(30) == 0, s.said()
        session.nothing_left()

    @step("a closed terminal ends an AppImage's launcher alone: the session goes on, and its files stay mounted")
    def _(session):
        # The AppImage's runtime gives its program the end of a pipe, and unmounts once nobody holds it any more.
        runtime, held = os.pipe()
        try:
            with Start(session, {"APPIMAGE": "stay"}, pass_fds=(held,)) as s:
                os.close(held)
                pid = session.daemon()
                until(60, "the window", lambda: session.ctl("module", "wait", "basecamp_shell", "--instance", "shell",
                                                            "--state", "ready", check=False) == 0)
                time.sleep(2)
                os.killpg(s.process.pid, signal.SIGHUP)
                assert s.exit(10) == -signal.SIGHUP, s.said()
            assert session.daemons() == [pid], session.daemons()
            assert not select.select([runtime], [], [], 1)[0], "the mount would be gone while logosd runs"
            session.ctl("module", "start", "package_manager_ui_view", "--instance", "package_manager_ui_view")
            session.ctl("daemon", "stop", "--wait")
            session.nothing_left()
            assert select.select([runtime], [], [], 5)[0] and os.read(runtime, 1) == b"", "the mount would stay"
        finally:
            os.close(runtime)

    @step("Ctrl+C again and again while a stop is slow")
    def _(session):
        with session.start(APPIMAGE="stay") as s:
            pid = session.daemon()
            until(60, "the window", lambda: session.ctl("module", "wait", "basecamp_shell", "--instance", "shell",
                                                        "--state", "ready", check=False) == 0)
            time.sleep(2)
            session.daemons()
            host = next(p for p, c in session.seen.items() if p != pid and "host" in c)
            os.kill(host, signal.SIGSTOP)
            try:
                for _ in range(4):
                    s.ctrl_c()
                    time.sleep(0.3)
                assert s.process.poll() is None and pid in processes(), "the stop was not slow: " + s.said()
            finally:
                os.kill(host, signal.SIGCONT)
            assert s.exit(60) == 0, s.said()
        session.nothing_left()

    @step("an AppImage ends when its session is stopped by command")
    def _(session):
        with session.start(APPIMAGE="stay") as s:
            session.daemon()
            until(60, "the window", lambda: session.ctl("module", "wait", "basecamp_shell", "--instance", "shell",
                                                        "--state", "ready", check=False) == 0)
            time.sleep(2)
            session.ctl("daemon", "stop", "--wait")
            assert s.exit(10) == 0, s.said()
        session.nothing_left()


def main(test):
    for d in (WORK, env["HOME"], env["XDG_RUNTIME_DIR"]):
        os.makedirs(d, mode=0o700, exist_ok=True)
    shutil.copytree(PACKAGE, APP, symlinks=True)
    subprocess.run(["chmod", "-R", "u+w", APP], check=True)
    os.rename(CTL, CTL + ".real")
    with open(CTL, "w") as f:
        f.write(WRAPPER.format(python=sys.executable, held=HELD, real=CTL + ".real"))
    os.chmod(CTL, 0o755)
    test()
    failed = [name for name, ok in results if not ok]
    print(f"{len(results) - len(failed)} of {len(results)} steps passed, {len(left_out)} left out" + (":" if left_out else ""))
    for name, why in left_out:
        print(f"   left out: {name}: {why}")
    for name in failed:
        print("FAILED:", name)
    return 1 if failed or not results else 0


if __name__ == "__main__":
    sys.exit(main(test))
