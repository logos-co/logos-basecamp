"""The person's own access rules for an app: while it is there, gone, back, another version, or another publisher's. Run by
nix/launcher-end-test.nix with the apps of nix/own-rules-apps.nix, and by hand on macOS, where the apps open in the
window's own program; `b3sum` is needed.

    python3 -I launcher_own_rules_apps.py <Basecamp package> <work directory> <the apps' directory> <b1_store_driver>"""

import contextlib
import glob
import itertools
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, PACKAGE, env, main, only, processes, step, tree, until   # noqa: E402
from launcher_own_rules import path, refused, told, write   # noqa: E402
from launcher_renew import LINK_META, configuration, instances, logged, modules, package, result, running, starts   # noqa: E402

APPS, DRIVER = (os.path.abspath(a) for a in sys.argv[3:5])
NAME, BACKEND, VIEW = "own-rules-probe", "intents_probe_backend", "intents_probe_view"
FIRST, MORE, OTHERS = "1.0.0", "1.1.0", "1.2.0"   # MORE has another contract, OTHERS another key
RENAMED, WORKER = "1.3.0", "intents_probe_worker"   # the first key's, and what its module and its contract are called
MOVED = "1.4.0"                                     # the first key's: its module is called WORKER, and its contract is the first one
RULE = "policy add-rule"
ASKS = "--action=establish-route,renew-route,call --contract=intents_module"
ALLOW = f"{RULE} --kind=allow --subject-module={BACKEND} {ASKS} --method=register_handler"
FORBID = f"{RULE} --kind=deny --subject-module={BACKEND} --action=call --contract=intents_module --method=cancel_intent"
CONTROL = f"{RULE} --kind=allow --subject-instance=lcn_call --scope=runtime-control --method=stop_module --target-module={BACKEND}"
ITS_OWN = f"{RULE} --kind=deny --subject-instance=lcn_call --action=call --contract={BACKEND} --method=answer"

VIEWS_RUN_ALONE = os.path.exists(PACKAGE + "/bin/lcn-qt-view-host")   # else they are a part of the window's program. APP is not there yet

env["QT_FORCE_STDERR_LOGGING"] = "1"   # else Qt writes to the journal where there is one, and nowhere here


def prepared(session):
    """A session that trusts both keys and has the five versions in its catalog."""
    starts(session, APP, 1)
    for key in ("one", "two"):
        with open(f"{APPS}/{key}.hex") as f:
            session.ctl("trust", "anchor", "add", "--kid", key, "--key", f.read().strip(), "--development", NAME)
    store = session.dir + "/state/local-store"
    os.makedirs(store, exist_ok=True)
    for name in os.listdir(APPS + "/objects"):
        shutil.copyfile(f"{APPS}/objects/{name}", f"{store}/{name}")
        os.chmod(f"{store}/{name}", 0o600)
    with running(session, APP):
        session.ctl("catalog", "reload", "--storage", "local", "--file", APPS + "/catalog.cbor")


def driver(session, command, version, *more, refused=None):
    names = " ".join(f"{first}={present}" for first, present in instances(session).items())
    r = subprocess.run([DRIVER, command, session.dir, APP + "/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor",
                        NAME, version, *more], env={**env, "BASECAMP_PRESENT_NAMES": names}, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=120)
    said = (r.stdout + r.stderr)[-600:]
    assert refused in said if refused else r.returncode == 0, f"{command} {version}: {said}"


def seen(session, version):
    """The shell has written this version down as one that is there."""
    try:
        with open(path(session, "known-apps.cbor"), "rb") as f:
            return NAME.encode() in (b := f.read()) and version.encode() in b
    except FileNotFoundError:
        return False


def puts_in(session, version):
    install.number += 1
    driver(session, "install-expect-ok", version, f"own-rules-{install.number}")


def install(session, version):
    puts_in(session, version)
    until(30, version + " in the list", lambda: seen(session, version))


install.number = 0


def remove(session, version):
    driver(session, "uninstall-expect-ok", version)
    until(30, "it is gone", lambda: not of(session, BACKEND))


def of(session, module):
    return next((m for m in modules(session).values() if m["module"] == module), None)


def starts_backend(session, module=BACKEND):
    session.ctl("module", "start", module, "--instance", of(session, module)["instance"])
    until(30, "the app runs", lambda: of(session, module)["state"] == "ready", every=0.3)


def calls(session, module, method, request):
    return result(session, "call", module, method, "--instance", of(session, module)["instance"], "--request", json.dumps(request))


def may_register(session, module=BACKEND):
    """Whether intents_module answers the app's register_handler, which only a rule of the person's lets it do."""
    if of(session, module)["state"] != "ready":
        starts_backend(session, module)
    number = calls(session, module, "ask", {"method": "register_handler", "intent": "basecamp.apps.launch"})["number"]
    got = until(40, "the app's answer", lambda: (a := calls(session, module, "answer", {}))["done"] and a["number"] == number and a, every=0.3)
    print(f"   register_handler: {got['stage']}: {got['text'][:120]}")
    assert got["stage"] == "answer" or got["text"].startswith("NOT_AUTHORISED"), got
    return got["stage"] == "answer"


def own_roots(session):
    """The roots of the app's contracts, by the descriptions that have its name."""
    for name in os.listdir(path(session, "known-contracts")):
        with open(path(session, "known-contracts/" + name), "rb") as f:
            if BACKEND.encode() in f.read():
                yield name.removesuffix(".lcnbd")


def may_ask(session, answered, root=None, module=BACKEND):
    """Whether logosctl's own call of the app's method, by this contract, is answered."""
    if of(session, module)["state"] != "ready":
        starts_backend(session, module)
    code = session.ctl("call", module, "answer", "--instance", of(session, module)["instance"],
                       *(("--contract", root) if root else ()), "--request", "{}", check=False)
    assert code == (0 if answered else 4), f"exit {code} for {root}: {session.told}"   # 4: NOT_AUTHORISED


def clicks(session):
    with open(APP + LINK_META) as f:
        root = json.load(f)["contract_root"]
    shell = instances(session)["shell"]
    until(30, "the shell takes the link", lambda: result(session, "call", "basecamp_shell", "--instance", shell, "--contract", root,
                                                         "open_link", "url=basecamp://app/" + NAME).get("accepted"), every=1)


def shell_said(session, words):
    return sum(open(f, errors="replace").read().count(words) for f in glob.glob(session.dir + "/logs/**/*", recursive=True)
               if os.path.isfile(f))


def opens(session, backend=BACKEND):
    clicks(session)
    until(40, "the app opens", lambda: of(session, VIEW)["state"] == "ready" and of(session, backend)["state"] == "ready", every=0.5)


def does_not_start(session, backend):
    """The window starts an app as `logosctl` does, so a rule against that start is for both. The app is not held back for it."""
    refused = f'Failed to load core dependency "{backend}" for "{NAME}"'
    before, held = shell_said(session, refused), shell_said(session, "of your rules is for " + NAME)
    clicks(session)
    until(20, "the window's start is refused too", lambda: shell_said(session, refused) > before, every=0.3)
    assert shell_said(session, "of your rules is for " + NAME) == held, "the app is held back"
    assert of(session, backend)["state"] == "unloaded", modules(session)


def is_held(session, words="One of your rules is for own-rules-probe. Restart Basecamp to open it.", backend=BACKEND):
    before = shell_said(session, words)
    clicks(session)
    until(20, "the shell says why", lambda: shell_said(session, words) > before, every=0.3)
    assert all(of(session, m)["state"] == "unloaded" for m in (backend, VIEW)), modules(session)


def window_of(session):
    """The window's process. On Linux its command line is the same as that of each module's host, and only its program's name tells it."""
    ps = processes()
    names = subprocess.run(["ps", "-axo", "pid=,ucomm="], capture_output=True, text=True, check=True).stdout.splitlines()
    windows = {int(pid) for pid, name in (line.split(None, 1) for line in names) if name.strip() == "lcn-qt-host"}
    return next((p for d in session.daemons() for p in tree(d, ps) if p in windows), None)


@contextlib.contextmanager
def stands_still(pid):
    os.kill(pid, signal.SIGSTOP)
    try:
        yield
    finally:
        os.kill(pid, signal.SIGCONT)


@contextlib.contextmanager
def app_is_first(session):
    """`running`, and the app that was open at the last end is there before the window has read the installed apps."""
    def hold():
        window = until(60, "the window's process", lambda: window_of(session), every=0.02)
        until(30, "it has begun", lambda: "LcnCoreRuntime: NON-PRODUCTION" in session.log(), every=0.01)
        with stands_still(window):
            until(60, "logosd starts the app's view", lambda: f"Sandbox configured for plugin={VIEW}" in session.log())
            time.sleep(2)
    holds = threading.Thread(target=hold)
    holds.start()
    with running(session, APP):
        holds.join()
        yield


@contextlib.contextmanager
def app_is_started(session):
    """`running`, and somebody starts the app's view by command once the window has read the installed apps."""
    with running(session, APP):
        until(30, "the window has the list", lambda: "the installed apps are read" in session.log())
        assert of(session, VIEW)["state"] == "unloaded", modules(session)
        starts_backend(session, VIEW)
        yield


@contextlib.contextmanager
def before_logosd(what):
    """The start does this once its own files are written: the shell reads them after that."""
    logosd = APP + "/bin/logosd"
    os.rename(logosd, logosd + ".real")
    with open(logosd, "w") as f:
        f.write(f"#!{sys.executable} -IS\nimport os, sys\n{what}\nos.execv({logosd + '.real'!r}, [{logosd!r}] + sys.argv[1:])\n")
    os.chmod(logosd, 0o755)
    try:
        yield
    finally:
        os.replace(logosd + ".real", logosd)


class Late:
    """What late_logosd.py holds back."""

    def __init__(self, session):
        self.told, self.go = session.dir + ".held", session.dir + ".go"
        for f in (self.told, self.go):
            with contextlib.suppress(FileNotFoundError):
                os.remove(f)

    def held(self, what=""):
        with contextlib.suppress(FileNotFoundError), open(self.told) as f:
            return sum(" held: " in line and what in line for line in f)
        return 0

    def answers(self):
        open(self.go, "w").close()


@contextlib.contextmanager
def late_logosd(session):
    """logosd answers nothing that the window asks until `answers()`, as while it writes to a slow disk."""
    late = Late(session)
    argv = [sys.executable, "-I", os.path.join(os.path.dirname(os.path.abspath(__file__)), "late_logosd.py"),
            path(session, "run/logosctl.sock"), late.told, late.go]
    with before_logosd(f"""if (first := os.fork()) == 0:
    if os.fork() == 0:
        os.setsid()
        nothing = os.open(os.devnull, os.O_RDWR)
        for fd in range(3):
            os.dup2(nothing, fd)
        os.closerange(3, 256)
        os.execv({argv[0]!r}, {argv!r})
    os._exit(0)
os.waitpid(first, 0)"""):
        try:
            yield late
        finally:
            late.answers()


def line_for_the_package(session):
    """What the log offers for every module of the app; the window has the same."""
    lines = logged(session)
    line = lines[max(i for i, one in enumerate(lines) if one.startswith("This one says the same of every module of the app")) + 1].strip()
    assert shell_said(session, "from another publisher too: " + line), "the window has another line than the launcher"
    print("   the log's line:", line)
    return line


def line_to_copy(session):
    return next(line.strip() for line in reversed(logged(session)) if RULE in line and "--subject-signer" in line)


def test():
    @step("an allow holds for its app alone: it waits while the app is gone, and never passes to another key")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
            assert not may_register(session)
        write(session, ALLOW, FORBID)
        with running(session, APP):
            assert may_register(session)
            before = told()
            remove(session, FIRST)
        starts(session, APP, 1)
        assert told() != before, "the window said nothing"
        before = told()
        lines = len(logged(session))
        starts(session, package(2), 2)
        starts(session, package(3), 3)
        assert not [line for line in logged(session)[lines:] if RULE in line], logged(session)[lines:]
        denies = [r for r in configuration(session)["policy"]["rules"] if r["kind"] == "deny" and r["subject"].get("modules") == [BACKEND]]
        assert len(denies) == 1, denies
        with running(session, package(3)):
            install(session, FIRST)
            assert may_register(session), "the same app is back, and the allow does not hold"
            remove(session, FIRST)
            install(session, OTHERS)
            assert not may_register(session), "the allow passed to another key"
        with running(session, package(3)):
            assert not may_register(session), "the allow passed to another key at a start"
        new = line_to_copy(session)
        # The line in other words, and a second one of the same words: neither is for the other key's app.
        write(session, ALLOW.replace("renew-route,call", "call,renew-route"), ALLOW, FORBID)
        with running(session, package(3)):
            assert not may_register(session), "the allow passed with an edit"
        write(session, new, FORBID)
        with running(session, package(3)):
            assert may_register(session), "the line that the log gave does not hold: " + new

    @step("an allow with the package's name and no key: the app can be removed and installed again in one run")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, ALLOW + " --subject-package=" + NAME)
        with running(session, APP):
            remove(session, FIRST)
            install(session, FIRST)
            assert may_register(session)

    @step("a rule for an app that is gone: no mistake, also when the list of apps is lost; a new line then is one")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
            remove(session, FIRST)
        write(session, ALLOW, FORBID)   # it came and went in one run, before there was a rule
        starts(session, APP, 1)
        os.remove(path(session, "known-apps.cbor"))
        starts(session, APP, 1)
        write(session, ALLOW, FORBID, ALLOW.replace("register_handler", "register_presenter"))
        os.remove(path(session, "known-apps.cbor"))
        refused(session, APP, "own-changes", "line 3", BACKEND)
        write(session, FORBID)
        with running(session, APP):
            install(session, FIRST)
            instance = of(session, BACKEND)["instance"]
        # The name of an installation: a deny may have it, and is told. An allow may not.
        write(session, by_name := FORBID.replace(f"--subject-module={BACKEND}", f"--subject-instance={instance}"))
        starts(session, APP, 1)
        assert [line for line in logged(session) if instance + " is for this installation alone" in line and BACKEND in line], logged(session)
        write(session, by_name, ALLOW.replace(f"--subject-module={BACKEND}", f"--subject-instance={instance}"))
        refused(session, APP, "own-changes", "line 2", BACKEND)

    @step("a deny on an app's own contract: another contract does not open before the next start, and then it is refused too")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
            may_ask(session, True)
            old = set(own_roots(session))
        assert len(old) == 1, old
        write(session, ITS_OWN)
        with running(session, APP):
            may_ask(session, False)
            remove(session, FIRST)
            install(session, OTHERS)        # the same contract
            opens(session)
        with running(session, APP):
            remove(session, OTHERS)
            install(session, MORE)
            is_held(session)
            starts_backend(session)         # the person's own door, and it is said
            until(20, "the shell says that it runs", lambda: shell_said(session, "runs, but no rule of this start covers it"), every=0.5)
        roots = set(own_roots(session))
        assert len(roots) == 2 and old < roots, (old, roots)
        with running(session, APP):
            opens(session)
            may_ask(session, False, *(roots - old))
        denied = [s["contract"]["schema_root"] for r in configuration(session)["policy"]["rules"] if r["kind"] == "deny"
                  for s in r["scopes"] if "contract" in s]
        assert all(bytes.fromhex(root) in denied for root in roots), (roots, denied)
        write(session)
        with running(session, APP):         # and it was the rule that refused
            may_ask(session, True, *(roots - old))

    # In the window the app is open, and nobody has clicked it there. Whoever came first, and however late the window hears of the new
    # version, its tab goes with the version that it shows, so that the next click is a start and the rule is asked.
    for comes, late in itertools.product((app_is_first, app_is_started), (False, True)):
        with only(VIEWS_RUN_ALONE or comes is app_is_started, "no app comes back by itself there"):
            @step("a deny on an app's own contract: an open app that is installed anew is held back. "
                  + ("The app was there before the window had its list" if comes is app_is_first else "It was started by command")
                  + (", and the window hears of the new version when it is there" if late else ""))
            def _(session):
                prepared(session)
                with running(session, APP):
                    install(session, FIRST)
                write(session, ITS_OWN)
                with running(session, APP):
                    remove(session, FIRST)
                    install(session, OTHERS)        # the same contract
                    opens(session)
                    for module in (VIEW, BACKEND) if comes is app_is_started else ():
                        session.ctl("module", "stop", module, "--instance", of(session, module)["instance"])
                with comes(session):
                    until(30, "the app is open", lambda: f'Successfully loaded UI app surface: "{NAME}"' in session.log())
                    assert ("until the installed apps are read, these views wait" in session.log()) == (comes is app_is_first)
                    tabs = re.findall(r'Added plugin dock to WorkspaceArea: (".*") \(module: "(.*?)"', session.log())
                    print("   tabs:", tabs)
                    assert [app for _, app in tabs] == [NAME], "not in one tab of its own name"
                    with stands_still(window_of(session)) if late else contextlib.nullcontext():
                        remove(session, OTHERS)
                        puts_in(session, MORE)
                    until(30, MORE + " in the list", lambda: seen(session, MORE))
                    until(20, "the tab goes", lambda: f"{NAME} was removed, or is installed anew: its tab is closed" in session.log())
                    is_held(session)

    @step("a deny on an app's own contract: with another name for it the app does not open, until the line has that name")
    def _(session):
        renamed = "One of your rules is for a contract that own-rules-probe had in another version."
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, ITS_OWN)
        with running(session, APP):
            may_ask(session, False)
            remove(session, FIRST)
            install(session, RENAMED)
            is_held(session, renamed, WORKER)
            for words in (f"The rule is for the contract: {BACKEND}", f"This version has: {WORKER}", "Such a rule is for the contract or module"):
                assert shell_said(session, words), words
        with running(session, APP):
            is_held(session, renamed, WORKER)
            may_ask(session, True, module=WORKER)         # no rule covers it, so it has to be held
        write(session, ITS_OWN.replace(BACKEND, WORKER))
        with running(session, APP):
            opens(session, WORKER)
            may_ask(session, False, module=WORKER)

    @step("a deny on an app's own contract: with another name for its module alone the app opens, and the rule holds there")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, ITS_OWN)
        with running(session, APP):
            may_ask(session, False)
            remove(session, FIRST)
            install(session, MOVED)
            opens(session, WORKER)
            may_ask(session, False, module=WORKER)
        with running(session, APP):
            opens(session, WORKER)
            may_ask(session, False, module=WORKER)
        write(session)
        with running(session, APP):         # and it was the rule that refused
            may_ask(session, True, module=WORKER)

    @step("a deny that names the app's module: with another name for it the app does not open, and the line for its package goes on")
    def _(session):
        by_package = f"{RULE} --kind=allow --subject-package={NAME} {ASKS} --method=register_handler"
        forbid = FORBID.replace("cancel_intent", "register_handler")
        renamed = "One of your rules is for a module that own-rules-probe had in another version."
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, by_package)
        with running(session, APP):
            assert may_register(session), "the app may not, without a deny"
        write(session, by_package, forbid)
        with running(session, APP):
            assert not may_register(session)
            opens(session)
        with running(session, APP):                       # a new start: on macOS the question of opens() still waits in that one
            remove(session, FIRST)
            install(session, RENAMED)
            is_held(session, renamed, WORKER)
            for words in (f"The rule is for the module: {BACKEND}", f"This version has: {VIEW}, {WORKER}"):
                assert shell_said(session, words), words
        with running(session, APP):                       # a start makes the rules anew, and none covers it
            is_held(session, renamed, WORKER)
            starts_backend(session, WORKER)               # the person's own door shows what the hold is for
            assert may_register(session, WORKER), "the deny by the former name covers the new one: nothing had to be held"
        lasting = line_for_the_package(session)
        assert lasting == forbid.replace(f"--subject-module={BACKEND}", f"--subject-package={NAME}"), lasting
        write(session, by_package, lasting)
        with running(session, APP):
            opens(session, WORKER)
            assert not may_register(session, WORKER), "the line for the package does not hold"
            remove(session, RENAMED)
            install(session, FIRST)                       # a module that this start's rules have not seen
            assert not may_register(session), "the line for the package does not hold for a module that comes later"
            before = told()
            remove(session, FIRST)
        with running(session, APP):                       # nobody has the package now: Basecamp opens, and says it
            until(30, "the window says it", lambda: told() != before, every=0.5)
            assert any(line.startswith("line 2 ") or lasting in line for line in logged(session) if "is not installed. The rule stays in force" in line), logged(session)[-20:]
            install(session, RENAMED)
            opens(session, WORKER)
            assert not may_register(session, WORKER), "the line for the package does not hold for the app that came back"

    @step("a deny on starting the app's module: with another name for it the app does not open, and the line for its package goes on")
    def _(session):
        no_start = f"{RULE} --kind=deny --subject-instance=logosctl --scope=module-execution --action=start --target-module={BACKEND}"

        def is_refused(module):
            assert of(session, module)["state"] == "unloaded", modules(session)
            code = session.ctl("module", "start", module, "--instance", of(session, module)["instance"], check=False)
            print("   start, forbidden:", session.told.strip()[-200:])
            assert code != 0 and of(session, module)["state"] == "unloaded", "started all the same"

        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, no_start)
        with running(session, APP):
            is_refused(BACKEND)
            remove(session, FIRST)
            install(session, RENAMED)
            is_held(session, "One of your rules is for a module that own-rules-probe had in another version.", WORKER)
        with running(session, APP):
            is_held(session, "One of your rules is for a module that own-rules-probe had in another version.", WORKER)
            starts_backend(session, WORKER)               # nothing covers it, so it has to be held
        lasting = line_for_the_package(session)
        assert lasting == no_start.replace(f"--target-module={BACKEND}", f"--target-package={NAME}"), lasting
        write(session, lasting)
        with running(session, APP):
            is_refused(WORKER)
            does_not_start(session, WORKER)
        write(session)
        with running(session, APP):
            starts_backend(session, WORKER)               # and it was the rule that refused
            opens(session, WORKER)

    @step("a version that has a module more than the one before, and a rule for another one of the app: it opens, and the log says it")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, FORBID.replace(BACKEND, VIEW))
        with running(session, APP):
            remove(session, FIRST)
            install(session, RENAMED)
            until(20, "it is said", lambda: shell_said(session, f"has something new, the module {WORKER}. One of your rules is for its module {VIEW}"), every=0.5)
            opens(session, WORKER)

    @step("an update of Basecamp with an app and its rules: the rules hold for the new parts, and the app opens")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, ALLOW, FORBID)
        starts(session, APP, 1)
        starts(session, package(2), 2)
        with running(session, package(2)):
            assert may_register(session), "the allow does not hold for the renewed intents"
            opens(session)

    @step("a rule that lets something control the app: the app goes on, and one that was removed is installed after a restart")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        write(session, CONTROL)
        for app in (APP, package(2)):
            with running(session, app):
                opens(session)
                may_ask(session, True)
        with running(session, package(2)):
            remove(session, FIRST)
            driver(session, "install-expect-ok", FIRST, "while-the-rule-holds", refused="cannot be set up: ")
            assert not of(session, BACKEND), modules(session)
        with running(session, package(2)):
            install(session, FIRST)
            opens(session)
        with running(session, package(2)):   # and with the rule again
            opens(session)

    @step("without the facts of the start an app of this run does not open, and with some that others can write none does")
    def _(session):
        prepared(session)
        facts = path(session, "own-changes-state.cbor")
        words = "Basecamp cannot see whether one of your rules is for own-rules-probe."
        for spoil, none_opens in ((f"os.chmod({facts!r}, 0o666)", True), (f"os.remove({facts!r})", False)):
            with before_logosd(spoil), running(session, APP):
                install(session, FIRST)
                is_held(session, words)
            with before_logosd(spoil), running(session, APP):
                if none_opens:
                    is_held(session, words)
                else:
                    opens(session)          # it was there at the start
            with running(session, APP):
                remove(session, FIRST)

    with only(not VIEWS_RUN_ALONE, "each view has a process of its own, so no app is new to the window"):
        @step("an app that is new to the window opens in the running one [G1477]")
        def _(session):
            prepared(session)
            with running(session, APP):
                def window():
                    return next((g for g in result(session, "group", "ls")["groups"] if g["name"] == "ui"), None)
                host = window()["host_pid"]
                install(session, FIRST)
                opens(session)
                assert window()["host_alive"] and window()["host_pid"] == host, window()
                assert shell_said(session, NAME + " opens after a restart of the window") == 0, "the notice"

    @step("logosd answers the window's first question after more than 10 s: the installed app opens in the same window")
    def _(session):
        prepared(session)
        with running(session, APP):
            install(session, FIRST)
        with late_logosd(session) as late, running(session, APP):
            began = time.monotonic()
            assert late.held(), "the window asked logosd nothing"   # the window is there, without an answer
            clicks(session)
            until(20, "the window asks again", lambda: late.held() >= 2)
            time.sleep(max(0.0, 10 - (time.monotonic() - began)))
            assert of(session, VIEW)["state"] == "unloaded", modules(session)
            assert shell_said(session, "logosd has answered late") == 0
            # A question more would be one that the window stands still for.
            assert late.held() == late.held("daemon-info") == 2, "the window asked more than who logosd is"
            late.answers()
            until(40, "the app opens", lambda: of(session, VIEW)["state"] == "ready" and of(session, BACKEND)["state"] == "ready", every=0.5)
            assert shell_said(session, "logosd has answered late") == 1


if __name__ == "__main__":
    sys.exit(main(test))
