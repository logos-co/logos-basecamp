"""https_fetch_module starts with Basecamp, so an app comes from a web address without anything more; and Basecamp starts without
it. Run by nix/launcher-end-test.nix with the apps of nix/own-rules-apps.nix, and by hand on macOS; `b3sum` is needed.

    python3 -I launcher_web_install.py <Basecamp package> <work directory> <the apps' directory> <b1_store_driver>"""

import contextlib
import glob
import os
import shutil
import signal
import subprocess
import sys
import threading
import time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, WORK, Session, main, processes, step, until   # noqa: E402
from launcher_own_rules import write   # noqa: E402
from launcher_own_rules_apps import APPS, FIRST, MORE, NAME, driver   # noqa: E402
from launcher_renew import MOVES_AGAIN_UNRUN, instances, modules, package, running   # noqa: E402

# From the window to the installed app. The Package Manager's pause after a refused route is 1, 2, 4 … 60 s.
AT_ONCE_S = 12.0
FETCH = "https_fetch_module"
NO_START = "policy add-rule --kind=deny --subject-instance=orchestrator --scope=module-execution --action=start --target-module=" + FETCH
NOBODY_ANSWERS = "the route to the binding's provider is not established"
THE_MODULES_WORDS = "only https:// URLs are permitted"   # it says so before it asks anybody


class WebServer:
    """Has the app's package, and keeps what it was asked for."""

    def __init__(self):
        self.asked = asked = []

        class Answers(SimpleHTTPRequestHandler):
            def __init__(self, *args):
                super().__init__(*args, directory=APPS + "/web")

            def log_request(self, code="-", size="-"):
                asked.append((self.path, int(code)))
        while True:   # the catalog has room for a port of five digits
            self.server = ThreadingHTTPServer(("127.0.0.1", 0), Answers)
            if self.server.server_port > 9999:
                break
            self.server.server_close()
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def catalog(self, session):
        """The app's key, and the catalog that names this server, as a person gives them to a Basecamp that runs."""
        trust(session)
        with open(APPS + "/web.cbor", "rb") as f:
            whole = f.read()
        assert whole.count(b":99999/") == 1
        file = os.path.join(WORK, "web.cbor")
        with open(file, "wb") as f:
            f.write(whole.replace(b":99999/", b":%05d/" % self.server.server_port))
        digest = subprocess.run(["b3sum", "--no-names", file], check=True, capture_output=True, text=True).stdout.strip()
        stored = f"{session.dir}/state/local-store/{digest}"
        shutil.copyfile(file, stored)
        os.chmod(stored, 0o600)
        session.ctl("catalog", "reload", "--storage", "local", "--file", file)

    def gave(self):
        return [path for path, code in self.asked if code in (200, 206)]


@contextlib.contextmanager
def web_server():
    web = WebServer()
    try:
        yield web
    finally:
        web.server.shutdown()
        web.server.server_close()


def prepared(session, app=APP):
    """A session whose module may ask a web server of this computer. It has run once: only then can that be set."""
    with running(session, app):
        pass
    may_ask_this_computer(session)


def may_ask_this_computer(session):
    session.ctl("daemon", "config", "module-config", instances(session)["https_fetch"], "--patch-json",
                '{"allow_insecure_loopback_for_tests": true}')


def fetch(session):
    return next((m for m in modules(session).values() if m["module"] == FETCH), None)


def install(session, version=FIRST, refused=None):
    install.number += 1
    driver(session, "install-expect-ok", version, f"web-{install.number}", refused=refused)


install.number = 0


def only_the_web_is_missed(session, web, words):
    """Basecamp runs without the module: an app of the local store comes as ever, and one from the web says why it does not."""
    for name in os.listdir(APPS + "/objects"):
        shutil.copyfile(f"{APPS}/objects/{name}", f"{session.dir}/state/local-store/{name}")
        os.chmod(f"{session.dir}/state/local-store/{name}", 0o600)
    session.ctl("catalog", "reload", "--storage", "local", "--file", APPS + "/catalog.cbor")
    trust(session)
    install(session, MORE)
    web.catalog(session)
    install(session, refused=words)
    assert not web.asked, web.asked


def trust(session):
    with open(APPS + "/one.hex") as f:
        session.ctl("trust", "anchor", "add", "--kid", "one", "--key", f.read().strip(), "--development", NAME)


def another(name):
    """A copy of the package, and its https_fetch_module."""
    to = os.path.join(WORK, name)
    shutil.copytree(APP, to, symlinks=True)
    found = glob.glob(to + "/lib/logos-core/liblogos_https_fetch_module.*")
    assert len(found) == 1, found
    return to, found[0]


def test():
    @step("a new session, right after the window is there: the module answers, and in the next start an app comes from the web server")
    def _(session):
        first, took = [], []
        for again in range(5):
            one = Session(f"{os.path.basename(session.dir)}-{again}")
            with web_server() as web:   # one for both starts: a catalog's number stands for the same addresses
                with running(one, APP):
                    window = time.monotonic()
                    web.catalog(one)
                    install(one, refused=THE_MODULES_WORDS)
                    first.append(time.monotonic() - window)
                assert not web.asked, web.asked
                may_ask_this_computer(one)
                with running(one, APP):
                    window = time.monotonic()
                    install(one)
                    took.append(time.monotonic() - window)
                assert "/1.0.0.lgx" in web.gave(), web.asked
        print("   seconds from the window to the module's refusal:", [round(t, 1) for t in first])
        print("   seconds from the window to the installed app:", [round(t, 1) for t in took])
        assert max(first + took) < AT_ONCE_S, (first, took)

    @step("until an app is asked for, the web server hears nothing")
    def _(session):
        prepared(session)
        with web_server() as web, running(session, APP):
            until(20, "it runs", lambda: fetch(session)["state"] == "ready")
            web.catalog(session)
            time.sleep(5)
            assert not web.asked, web.asked

    @step("a module that ends unexpectedly comes back by itself, and Basecamp stays")
    def _(session):
        prepared(session)
        with web_server() as web, running(session, APP):
            until(20, "it runs", lambda: fetch(session)["state"] == "ready")
            before = {i: m["state"] for i, m in modules(session).items()}
            hosts = {p for p, (_, c) in processes().items() if "logos-module-host" in c}
            session.ctl("module", "stop", FETCH, "--instance", fetch(session)["instance"])
            gone = until(10, "its process ends", lambda: hosts - set(processes()))
            assert len(gone) == 1, gone
            session.ctl("module", "start", FETCH, "--instance", fetch(session)["instance"])
            until(20, "it runs", lambda: fetch(session)["state"] == "ready")
            mine = {p for p, (_, c) in processes().items() if "logos-module-host" in c} - hosts
            assert len(mine) == 1, mine
            os.kill(mine.pop(), signal.SIGKILL)
            until(10, "logosd sees it", lambda: fetch(session)["state"] != "ready", every=0.02)
            until(30, "it is back", lambda: fetch(session)["state"] == "ready")
            assert {i: m["state"] for i, m in modules(session).items()} == before
            web.catalog(session)
            install(session)

    @step("a module that cannot start: Basecamp opens as ever, and the install says what is wrong")
    def _(session):
        app, module = another("broken")
        os.remove(module)
        with open(module, "w") as f:
            f.write("no library\n")
        prepared(session, app)
        with web_server() as web, running(session, app):
            until(20, "it fails", lambda: fetch(session)["state"] == "error")
            assert fetch(session)["failure"], fetch(session)
            only_the_web_is_missed(session, web, NOBODY_ANSWERS)

    @step("a package without the module: Basecamp opens as ever, and the install says what is wrong")
    def _(session):
        app, module = another("without")
        prepared(session, APP)   # the session has it, and the next package does not
        os.remove(module)
        with web_server() as web, running(session, app):
            assert fetch(session) is None, fetch(session)
            only_the_web_is_missed(session, web, "the source names no configured binding")

    @step("a person's own deny on the module holds, and Basecamp opens")
    def _(session):
        prepared(session)
        write(session, NO_START)
        with web_server() as web, running(session, APP):
            time.sleep(3)
            assert fetch(session)["state"] == "unloaded", fetch(session)
            only_the_web_is_missed(session, web, NOBODY_ANSWERS)

    # Red with a core before G1427, which cannot move a state twice: Basecamp is not released with such a core.
    @step("the module may not run, and three updates come: Basecamp opens each time, and it runs once it may")
    def _(session):
        prepared(session)
        write(session, NO_START)
        for number in (2, 3, 4):
            with contextlib.ExitStack() as opened:
                try:
                    opened.enter_context(running(session, package(number)))
                except AssertionError as e:
                    if number == 2 or MOVES_AGAIN_UNRUN:
                        raise
                    raise AssertionError("Basecamp did not open. The locked core is from before G1427 and cannot move a module's state twice without "
                                         "a start in between. Lock one that can: there is no release with this one") from e
                assert fetch(session)["state"] == "unloaded", fetch(session)
        assert MOVES_AGAIN_UNRUN, ("the locked core can move a state twice now. Set MOVES_AGAIN_UNRUN = True in launcher_renew.py: "
                                   "without it launcher-renew-test leaves steps out")
        write(session)
        with web_server() as web, running(session, package(4)):
            until(20, "it runs", lambda: fetch(session)["state"] == "ready")
            web.catalog(session)
            install(session)


if __name__ == "__main__":
    sys.exit(main(test))
