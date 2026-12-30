"""The view libraries of the built-in apps in a package that has none, as the signed macOS app is: the launcher makes them, in the
session. Run by nix/launcher-end-test.nix; on macOS by hand.

    python3 -I launcher_views.py <Basecamp package> <work directory>"""

import glob
import json
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, main, step   # noqa: E402

CANNOT = "The session's folder cannot be written: "


def apps():
    for path in sorted(glob.glob(APP + "/share/logos-basecamp/builtins/*/builtin.json")):
        with open(path) as f:
            yield path, json.load(f)


def files(session):
    """Where the launcher puts them: under their digests, so that a path never changes what it holds."""
    return [f"{session.dir}/built-in-views/{app['stub_digest']}/{app['stub']}" for _, app in apps()]


def right(session):
    for file in files(session):
        digest = os.path.basename(os.path.dirname(file))
        assert subprocess.run(["b3sum", "--no-names", file], capture_output=True, text=True, check=True).stdout.strip() == digest, file
        assert os.stat(file).st_mode & 0o777 == 0o600, file


def reaches(session, module, state, **more):
    return session.ctl("--timeout", "30s", "module", "wait", module, "--instance", module, "--state", state, **more) == 0


def views_run(session):
    for _, app in apps():
        for module in (app["backend"], app["view"]):
            session.ctl("module", "start", module, "--instance", module)
            reaches(session, module, "ready")


def ends(session):
    session.ctl("daemon", "stop", "--wait")
    session.nothing_left()


def test():
    @step("a package that has them: the session gets none")
    def _(session):
        session.starts()
        assert not os.path.exists(session.dir + "/built-in-views")

    for path, app in apps():
        os.remove(os.path.join(os.path.dirname(path), app["stub"]))

    @step("a package without them, and no session yet: both managers run")
    def _(session):
        with session.start() as s:
            assert s.exit(90) == 0, s.said()
        right(session)
        views_run(session)
        ends(session)

    @step("one is gone and one damaged: the next start has them right, and does not renew the session")
    def _(session):
        session.starts()
        config = session.dir + "/daemon-config.cbor"
        before = os.stat(config)
        first, second = files(session)
        os.remove(first)
        with open(second, "r+b") as f:
            f.seek(100)
            byte = f.read(1)[0]
            f.seek(100)
            f.write(bytes([byte ^ 1]))
        with session.start() as s:
            assert s.exit(90) == 0, s.said()
        right(session)
        views_run(session)
        ends(session)
        now = os.stat(config)
        assert (now.st_ino, now.st_mtime_ns) == (before.st_ino, before.st_mtime_ns), "the session was renewed"

    @step("one goes while Basecamp runs: what is open stays, and a second start has it right")
    def _(session):
        with session.start() as s:
            assert s.exit(90) == 0, s.said()
        views_run(session)
        os.remove(files(session)[0])
        view = next(apps())[1]["view"]
        reaches(session, view, "ready")
        session.ctl("module", "stop", view, "--instance", view)
        reaches(session, view, "unloaded")
        session.ctl("module", "start", view, "--instance", view, check=False)
        assert not reaches(session, view, "ready", check=False) and "the artifact cannot be read" in session.told, session.told
        with session.start() as s:
            assert s.exit(90) == 0, s.said()
        right(session)
        views_run(session)
        ends(session)

    @step("--config-only leaves them too, since its configuration names them")
    def _(session):
        with session.start_with("--config-only") as s:
            assert s.exit(30) == 0, s.said()
        right(session)

    @step("they cannot be written: the start ends and names the folder and the reason")
    def _(session):
        session.starts()
        folder = session.dir + "/built-in-views"
        shutil.rmtree(folder)
        open(folder, "w").close()
        with session.start() as s:
            assert s.exit(30) == 1 and f"{CANNOT}{session.dir} | {folder} cannot be made: " in s.said(), s.said()
        assert not session.daemons()
        os.remove(folder)
        session.starts()

    @step("a package whose builtin.json names another library, or a path for its name: the start ends")
    def _(session):
        path, app = next(apps())
        with open(path) as f:
            text = f.read()
        try:
            for old, new, words in ((app["stub_digest"], "0" * 64, "names another view library"),
                                    (app["stub"], "../" + app["stub"], "incomplete built-in Q5 app metadata"),
                                    (app["stub"], "/" + app["stub"], "incomplete built-in Q5 app metadata")):
                with open(path, "w") as f:
                    f.write(text.replace(old, new))
                with session.start() as s:
                    assert s.exit(30) == 1 and words in s.said(), s.said()
                assert not session.daemons()
        finally:
            with open(path, "w") as f:
                f.write(text)


if __name__ == "__main__":
    sys.exit(main(test))
