"""How long a start of Basecamp waits: as long as its logosd takes steps, and no longer once that hangs. What a second start and
a link do meanwhile. Run by nix/launcher-end-test.nix; on macOS by hand.

    python3 -I launcher_waits.py <Basecamp package> <work directory>"""

import contextlib
import fcntl
import os
import signal
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, WORK, SHELL_HOST, HELD, Start, main, only, processes, step, until   # noqa: E402

GO = os.path.join(WORK, "go")       # what is held goes on once it is there
SHOWN = os.path.join(WORK, "shown")  # what the launcher's window says; each window adds a line at its end
LINK = ("--uri", "basecamp://app/package_manager_ui")


@contextlib.contextmanager
def before(program, what):
    """A program of the package does this first, with the arguments that it gets."""
    for f in (GO, SHOWN):
        with contextlib.suppress(FileNotFoundError):
            os.remove(f)
    os.rename(program, program + ".real")
    with open(program, "w") as f:
        f.write(f"#!{sys.executable} -IS\nimport os, sys, time\n{what}\nos.execv({program + '.real'!r}, [{program!r}] + sys.argv[1:])\n")
    os.chmod(program, 0o755)
    try:
        yield
    finally:
        go()
        os.replace(program + ".real", program)


def go():
    open(GO, "w").close()


def steps(session):
    """logosd as on a slow disk: it writes its store again and again, and answers nobody."""
    store = session.dir + "/state/store/runtime-state.cbor"
    # The screen of `one_window` is for the launcher alone: there is none for Basecamp's own window.
    return before(APP + "/bin/logosd", f"os.environ.update(QT_QPA_PLATFORM='offscreen')\nos.environ.pop('DISPLAY', None)\n"
                                       f"while not os.path.exists({GO!r}):\n    os.utime({store!r})\n    time.sleep(0.2)")


def late_window():
    """The window's program is long in coming: logosd answers, and the shell is only loaded."""
    return before(SHELL_HOST, f"while not os.path.exists({GO!r}): time.sleep(0.05)")


def still_waits(seconds, *starts):
    for _ in range(int(seconds * 10)):
        time.sleep(0.1)
        for s in starts:
            assert s.process.poll() is None, f"it did not wait: exit {s.process.returncode}: {s.said()}"


def one_window(answer):
    """The launcher's window, with an answer: 0 for OK, 2 for Quit, None for one that stays until it is ended."""
    if sys.platform != "linux":
        return None
    notice = APP + "/bin/basecamp-notice"
    os.remove(notice)
    with open(notice, "w") as f:
        f.write(f"#!/bin/sh\n{{ echo \"$@\"; cat; echo; }} >> {SHOWN}\n" + (f"exit {answer}\n" if answer is not None else "exec sleep 600\n"))
    os.chmod(notice, 0o755)
    return {"QT_QPA_PLATFORM": "", "DISPLAY": ":0"}


TOLD = ("--still-starting Logos Basecamp is still starting\n"
        "After an update, or on a slow disk, this can take some minutes. The window opens by itself.\n")


def test():
    @step("a logosd that takes longer than the limit, and gets on: the start waits, and opens")
    def _(session):
        session.starts()
        with steps(session), Start(session, {}, "--timeout-ms", "5000") as s:
            still_waits(12, s)
            go()
            assert s.exit(90) == 0, s.said()
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a command of the launcher's that hangs: Ctrl+C ends the start all the same")
    def _(session):
        session.starts()
        with session.start(HOLD="wait_window", HOLD_S=600, DEAF=1) as s:
            s.held()
            hangs = [p for p, (_, c) in processes().items() if "wait_window" in c and session.dir in c]
            s.ctrl_c()
            try:
                assert s.exit(30) == 130, s.said()
                assert len(hangs) == 1 and hangs[0] not in processes(), hangs
            finally:
                for p in hangs:
                    with contextlib.suppress(ProcessLookupError):
                        os.kill(p, signal.SIGKILL)
        session.nothing_left()

    @step("a logosd that hangs: the start ends it, all that it began, and says so")
    def _(session):
        session.starts()
        # Before its first answer, and with the window still to come. The second one runs for a while first, and a busy disk can hold it for seconds.
        for answers, limit in ((False, 5), (True, 20)):
            with late_window(), Start(session, {}, "--timeout-ms", str(limit * 1000)) as s:
                pid = session.daemon()
                if answers:
                    until(60, "it answers", lambda: s.process.poll() is not None or session.ctl("status", check=False) == 0)
                    assert s.process.poll() is None, s.said()
                    until(60, "the window's program", lambda: session.daemons() and any("lcn-qt-host" in c for c in session.seen.values()))
                os.kill(pid, signal.SIGSTOP)
                assert s.exit(90) == 1 and f"has taken no step for {limit} s" in s.said(), s.said()
                go()
            session.nothing_left()
        session.starts()

    @step("a session that another one holds, and a logosd that is slow to see it: the start says that it is in use")
    def _(session):
        session.starts()
        with open(session.dir + "/lock", "r+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            # The first logosd has said it before the limit, and the second one runs at that moment.
            with before(APP + "/bin/logosd", "time.sleep(6)"), Start(session, {}, "--timeout-ms", "10000") as s:
                assert s.exit(40) == 1 and "the session is in use" in s.said(), s.said()
        session.nothing_left()

    @step("a logosd that hangs when a link is delivered: that comes to an end too, and nothing else does")
    def _(session):
        session.starts()
        session.ctl("daemon", "start", "--wait-ready")
        pid = session.daemons()[0]
        with Start(session, {"HOLD": "open_link", "HOLD_S": 2}, "--timeout-ms", "5000", *LINK) as s:
            s.held()
            os.kill(pid, signal.SIGSTOP)
            try:
                assert s.exit(40) == 1 and "failed to deliver" in s.said() and "has taken no step for 5 s" in s.said(), s.said()
            finally:
                os.kill(pid, signal.SIGCONT)
        assert session.daemons() == [pid]
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a window's program that hangs: a start with a link comes to an end and says so, and the session goes on")
    def _(session):
        session.starts()
        pids = os.path.join(WORK, "pids")
        with before(SHELL_HOST, f"with open({pids!r}, 'a') as f: f.write(str(os.getpid()) + ' ')"), session.start() as s:
            assert s.exit(90) == 0, s.said()
        logosd = session.daemons()
        with open(pids) as f:
            hosts = [int(p) for p in f.read().split()]
        for p in hosts:
            os.kill(p, signal.SIGSTOP)
        try:
            with Start(session, {}, "--timeout-ms", "20000", *LINK) as s:   # once that time, not twice
                assert s.exit(35) == 1 and "wait_window got no answer" in s.said(), s.said()
        finally:
            for p in hosts:
                os.kill(p, signal.SIGCONT)
        with Start(session, {}, *LINK) as s:
            assert s.exit(90) == 0, s.said()
        assert session.daemons() == logosd
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a second start and a link, while the first one's logosd gets on")
    def _(session):
        session.starts()
        with steps(session), Start(session, {}, "--timeout-ms", "5000") as first:
            until(20, "logosd starts", session.daemons)
            with Start(session, {"HOLD": "open_link", "HOLD_S": 0}, "--timeout-ms", "5000", *LINK) as second:
                still_waits(12, first, second)
                go()
                assert second.exit(90) == 0 and first.exit(90) == 0, second.said()
                assert os.path.exists(HELD), "no link was delivered"
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a second start and a link, while the first one's window is long in coming")
    def _(session):
        session.starts()
        with late_window(), session.start() as first:
            until(60, "the window's program", lambda: session.daemons() and any("lcn-qt-host" in c for c in session.seen.values()))
            with Start(session, {"HOLD": "open_link", "HOLD_S": 0}, *LINK) as second:
                still_waits(12, first, second)
                go()
                assert second.exit(90) == 0 and first.exit(90) == 0, second.said()
                assert os.path.exists(HELD), "no link was delivered"
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a second start whose tries somebody else's stop ends, while the first one's window is long in coming: it waits all the same")
    def _(session):
        session.starts()
        with late_window(), session.start() as first:
            until(60, "the window's program", lambda: session.daemons() and any("lcn-qt-host" in c for c in session.seen.values()))
            # Played: the shell is loaded in a tenth of a second, and a real stop hardly ever meets that.
            with session.start(ENDED="start") as second:
                still_waits(8, first, second)   # longer than what fails may last
                go()
                assert second.exit(90) == 0 and first.exit(90) == 0, second.said()
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("three starts at once of a session that is not made yet")
    def _(session):
        with session.start() as a, session.start() as b, session.start() as c:
            assert [s.exit(120) for s in (a, b, c)] == [0, 0, 0], a.said()
        assert len(session.daemons()) == 1
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    with only(sys.platform == "linux", "tst_still_starting has the window there"):
        in_its_window()


def in_its_window():
    @step("the window of a start that takes long: one for all, and it goes with the start")
    def _(session):
        session.starts()
        more = one_window(None)
        with steps(session), session.start(**more) as first, session.start(**more) as second:
            until(30, "the window", lambda: os.path.exists(SHOWN) and open(SHOWN).read())
            still_waits(3, first, second)
            assert open(SHOWN).read() == TOLD, open(SHOWN).read()
            go()
            assert first.exit(90) == 0 and second.exit(90) == 0, second.said()
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("that window while the session is made: one for all, and Quit ends them too")
    def _(session):
        more = one_window(2)
        with contextlib.suppress(FileNotFoundError):
            os.remove(SHOWN)
        with session.start(HOLD="init", HOLD_S=14, **more) as first, session.start(HOLD="init", HOLD_S=14, **more) as second:
            assert first.exit(40) == 130 and second.exit(40) == 130, second.said()
        assert open(SHOWN).read() == TOLD, open(SHOWN).read()
        session.nothing_left()   # it is made whole all the same
        session.starts()

    @step("OK in that window: it does not come again, and the start goes on")
    def _(session):
        session.starts()
        more = one_window(0)
        with steps(session), session.start(**more) as s:
            until(30, "the window", lambda: os.path.exists(SHOWN) and open(SHOWN).read())
            still_waits(15, s)
            go()
            assert s.exit(90) == 0, s.said()
            assert open(SHOWN).read() == TOLD, open(SHOWN).read()
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("Quit in that window: every start that waits ends, and logosd too")
    def _(session):
        session.starts()
        more = one_window(2)
        with steps(session), session.start(**more) as first, session.start(**more) as second:
            until(20, "logosd starts", session.daemons)
            assert first.exit(40) == 130 and second.exit(20) == 130, second.said()
            assert open(SHOWN).read() == TOLD, open(SHOWN).read()
        session.nothing_left()
        session.starts()


if __name__ == "__main__":
    sys.exit(main(test))
