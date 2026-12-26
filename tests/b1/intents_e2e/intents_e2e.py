"""What the apps ask through intents_module, in a whole Basecamp on an X server: who may ask, what the
person is shown, and what their answer does. Run by nix/intents-e2e-test.nix.

    python3 -I intents_e2e.py <Basecamp package> <catalog directory> <work directory>

Needs Xvfb, openbox and xdotool on PATH. The person is the X server's keyboard: a sheet takes only that.
Every step is tried, also after one that failed; the exit code is 1 when any did."""

import gzip
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

PACKAGE, CATALOG, WORK = (os.path.abspath(a) for a in sys.argv[1:4])
APP, SESS, USER = (os.path.join(WORK, d) for d in ("app", "sess", "user"))
CONFIG = os.path.join(SESS, "daemon-config.cbor")
STORE = SESS + "/state/local-store/"
# Form B: every view in the shell's own process, and an installed one only after a sheet of its own.
FORM_B = not os.path.exists(PACKAGE + "/bin/lcn-qt-view-host")

APPS, PACKAGES, PROBE = "app_manager_ui_backend", "package_manager_ui_backend", "intents_probe_backend"
SHIPPED = "openmetrics-ui"           # an app as its repository builds it
SHIPPED_VIEW = "openmetrics_ui_view"
PROBE_APP = "intents-probe-app"      # the test's own, in two versions
# The window's list of what runs is looked at every 2 s, and it takes three reloads: a start may be slower.
HELD_BACK_S = 9.0
# Without the shell's events a request is seen only by a look every 15 s.
SOON_S = 3.0
# The shell gives a view 30 s to come, counted from the app's start.
VIEW_TIMEOUT_S = 30.0

env = {k: v for k, v in os.environ.items()
       if k not in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORMTHEME", "LCN_QT_QML_DIR", "LCN_QT_PLUGINS_DIR", "WAYLAND_DISPLAY")}
env.update(HOME=os.path.join(WORK, "home"), QT_QPA_PLATFORM="xcb", LOGOS_NO_SCHEME_REGISTER="1",
           QML_IMPORT_PATH="", QML2_IMPORT_PATH="",
           QT_FORCE_STDERR_LOGGING="1")   # else Qt writes to the journal where there is one, and nowhere here
results = []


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
    return subprocess.run(args, env=env, stdin=subprocess.DEVNULL, text=True, timeout=kw.pop("timeout", 90), **kw)


def ctl(*args, timeout=60):
    """(exit code, the answer, its text)"""
    r = run(APP + "/bin/logosctl", "--session-dir", SESS, "--json", "--timeout", f"{timeout}s", *args,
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


def row(manager, name):
    """The package's row in a manager's list."""
    method = "apps_snapshot" if manager == APPS else "packages_snapshot"
    rows = call(manager, method, {"offset": 0, "limit": 100})["rows"]
    return next((r for r in rows if r.get("name") == name), None)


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

SHARE = "Trust App to Share Window"   # Form B's question


def sheets(word):
    """The shell's sheets on the screen that ask about `word` ("Install", "Uninstall", SHARE, ...)."""
    title = f"Basecamp .* {word}" + ("" if word == SHARE else " Package")
    return run("xdotool", "search", "--onlyvisible", "--name", title, capture_output=True).stdout.split()


def answer(word, what):
    window = until(20, f"the sheet to {word.lower()}", lambda: sheets(word))[-1]
    keys = {"no": ["space"],                                     # Cancel has the focus
            "yes": ["Tab", "space"] if word in ("Install", SHARE) else ["shift+Tab", "space"]}
    run("xdotool", "windowactivate", "--sync", window, check=True)
    if what == "closed":                                         # as by the button in its title
        run("xdotool", "windowquit", window, check=True)
    else:
        run("xdotool", "key", "--delay", "80", *keys[what], check=True)
    until(10, f"the sheet to {word.lower()} goes after \"{what}\"", lambda: window not in sheets(word))


def soon(what, start):
    took = time.monotonic() - start
    print(f"   {what} came after {took:.2f} s")
    assert took < SOON_S, "seen only by the slow look"


def shown(word, what, start):
    until(20, what, lambda: sheets(word), every=0.05)
    soon(what, start)


def ask(manager, method, name, word=None, **more):
    """A manager's request about a package, and its sheet, which has to come soon."""
    request = {"name" if manager == APPS else "package": name, **more}
    refused = []

    def asked():
        got = call(manager, method, request)
        if "failure" in got:
            refused[:] = [got["failure"]]
        return "handle" in got
    until(30, lambda: f"{manager} may ask: {refused}", asked, every=1)
    start = time.monotonic()
    if word:
        shown(word, f"the sheet of {method}", start)


def open_app():
    """App Manager's "Open"; the time of it."""
    start = time.monotonic()
    got = call(APPS, "launch_app", {"name": SHIPPED})
    assert "handle" in got, got
    return start


def shipped_state():
    return next((m["state"] for m in modules().values() if m["module"] == SHIPPED_VIEW), None)


def settled(manager, name):
    """How the manager's request about `name` ended: 2 approved, 3 denied, 4 cancelled, 5 failed."""
    r = until(40, lambda: f"an outcome for {name}: {row(manager, name)}",
              lambda: (r := row(manager, name)) and r["request_state"] > 1 and r, every=0.5)
    return r["request_state"], r["request_message"]


# ── Form B: an installed app in the shell's own process ─────────────────────

class Admissions:
    """Stands on logosctl's socket before the daemon, keeps each admission that the shell asks for, and
    changes the contents' root of the first `spoil` of them on the way."""

    def __init__(self, root, spoil):
        self.seen, self.spoil, self.root = [], spoil, root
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
                if look and b"admit-group-member" in body:
                    self.seen.append(decode(body)[0]["command"])
                    if self.spoil:
                        self.spoil -= 1
                        body = body.replace(self.root, self.root[::-1])
                b.sendall(head + body)
        except OSError:
            pass
        for s in (a, b):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def close(self):
        os.rename(self.path + ".daemon", self.path)
        time.sleep(0.2)
        self.server.close()


def window_group():
    return next(g for g in must("group", "ls")["groups"] if g["name"] == "ui")


def may_share_the_window():
    """The question about an installed app, each of its answers, and what the daemon hears of them."""
    record = next(p for p in must("package", "list")["packages"] if p["identity"]["package"] == SHIPPED)
    signer, root = record["signer"]["public_key"], record["manifest_commitment"]["value_root"]
    assert signer == open(CATALOG + "/pubkey.hex").read().strip(), signer

    def nothing_admitted():
        ui = window_group()
        assert ui["runtime_admissions"] == [] and not runs(SHIPPED_VIEW), ui
        return ui["host_pid"]

    daemon = Admissions(bytes.fromhex(root), spoil=1)
    try:
        shown(SHARE, "the question", open_app())
        if shutil.which("import"):
            run("import", "-window", "root", os.path.join(WORK, "question.png"))
        answer(SHARE, "no")
        time.sleep(1)
        assert not daemon.seen, daemon.seen
        host = nothing_admitted()

        shown(SHARE, "the question", open_app())
        answer(SHARE, "yes")                # for other contents than the installed ones: the daemon refuses
        until(10, "an admission", lambda: daemon.seen)
        time.sleep(1)
        assert nothing_admitted() == host, "the window was started again for a refused admission"

        shown(SHARE, "the question", open_app())
        answer(SHARE, "yes")
        until(10, "a second admission", lambda: len(daemon.seen) > 1)
    finally:
        daemon.close()
    for asked in daemon.seen:
        print("   asked of the daemon:", {k: v.hex() if isinstance(v, bytes) else v for k, v in asked.items()})
        assert (asked["module"], asked["signer"].hex(), asked["expected_manifest_root"].hex()) == (SHIPPED_VIEW, signer, root)
    until(60, "the app in the window that was started again",
          lambda: (g := window_group())["host_alive"] and g["host_pid"] != host and runs("basecamp_shell") and runs(SHIPPED_VIEW), every=0.3)
    ui = window_group()
    assert [(a["module"], a["signer"]) for a in ui["runtime_admissions"]] == [(SHIPPED_VIEW, signer)], ui
    assert SHIPPED_VIEW in [m["module"] for m in ui["live_members"]], ui
    shown_again = time.monotonic()
    until(30, "the window", lambda: run("xdotool", "search", "--onlyvisible", "--name", "Logos Basecamp", capture_output=True).stdout.split())
    print(f"   its window is there {time.monotonic() - shown_again:.1f} s after the app runs")
    open_managers()   # the window that was started again has only the app open


def probe(method, intent="basecamp.apps.launch"):
    """What the installed app gets for its own call: (how far it came, the words)."""
    number = call(PROBE, "ask", {"method": method, "intent": intent}, instance=probe_instance())["number"]
    got = until(40, "the probe's answer", lambda: (a := call(PROBE, "answer", instance=probe_instance()))["done"]
                and a["number"] == number and a, every=0.3)
    print(f"   {method}: {got['stage']}: {got['text'][:160]}")
    return got["stage"], got["text"]


def probe_instance():
    return next(i for i, m in modules().items() if m["module"] == PROBE)


# ── steps ───────────────────────────────────────────────────────────────────

def step(name):
    def wrap(f):
        print(f"== {name}", flush=True)
        start = time.monotonic()
        try:
            f()
            ok = True
        except (AssertionError, subprocess.SubprocessError, KeyError, StopIteration) as e:
            ok = False
            print(f"   {type(e).__name__}: {e}")
            pictures(name)
        results.append((name, ok))
        print(f"   {'ok' if ok else 'FAILED'} ({time.monotonic() - start:.1f} s)", flush=True)
    return wrap


def pictures(name):
    if shutil.which("import"):
        run("import", "-window", "root", os.path.join(WORK, f"failed-{len(results):02}.png"))
    titles = run("xdotool", "search", "--onlyvisible", "--name", ".", capture_output=True).stdout.split()
    print("   on the screen:", [run("xdotool", "getwindowname", w, capture_output=True).stdout.strip() for w in titles])


def prepare():
    """A session with a second intents_module: started first, and running before the shell's own one is."""
    shutil.copytree(PACKAGE, APP, symlinks=True)
    run("chmod", "-R", "u+w", APP, check=True)
    for d in (USER, env["HOME"]):
        os.makedirs(d, exist_ok=True)
    run(APP + "/bin/LogosBasecamp", "--config-only", "--session-dir", SESS, "--user-dir", USER, "--node-mode", "managed",
        "--development-trust", check=True)
    config, _ = decode(open(CONFIG, "rb").read())
    for entries in [v for v in config.values() if isinstance(v, list)]:
        for e in [e for e in entries if isinstance(e, dict) and e.get("instance") == "intents"]:
            twin = dict(e, instance="intents_twin")
            if "state_assignment" in twin:
                twin["state_assignment"] = "intents_twin"
            entries.insert(entries.index(e) + 1, twin)   # the shell starts the first one of the list again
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
         "--development", SHIPPED, PROBE_APP)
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
    return "".join(open(os.path.join(d, f), errors="replace").read()
                   for d, _, files in os.walk(SESS + "/logs") for f in files)


def test():
    prepare()
    must("daemon", "start", "--wait-ready", timeout=60)
    run(APP + "/bin/LogosBasecamp", "--session-dir", SESS, "--user-dir", USER, "--development-trust",
        "--timeout-ms", "60000", check=True, timeout=120)
    window = time.monotonic()
    must("catalog", "reload", "--storage", "local", "--file", CATALOG + "/catalog.cbor")

    @step("the window is there, and an intents_module of the same contract runs, before the shell's own one starts")
    def _():
        now = modules()
        assert now["intents_twin"]["state"] == "ready" and now["intents"]["state"] != "ready", now
        open_managers()
        for app in (APPS, PACKAGES):
            until(30, "the catalog in " + app, lambda: row(app, SHIPPED) and row(app, PROBE_APP), every=0.5)
        time.sleep(max(0.0, HELD_BACK_S - (time.monotonic() - window)))
        assert modules()["intents"]["state"] != "ready", "nothing holds intents back"
        print(f"   held back for {time.monotonic() - window:.1f} s")
        must("module", "start", "intents_module", "--instance", "intents")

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

    @step("App Manager: Open starts the app")
    def _():
        assert shipped_state() == "unloaded", shipped_state()
        if FORM_B:   # the shell asks first
            may_share_the_window()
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

    @step("after a restart of intents_module both managers' requests are answered again")
    def _():
        # The shell asks whether an instance of the module runs.
        must("module", "stop", "intents_module", "--instance", "intents_twin")
        must("module", "stop", "intents_module", "--instance", "intents")
        until(30, "stopped", lambda: modules()["intents"]["state"] != "ready", every=0.3)
        until(60, "the shell starts it again", lambda: modules()["intents"]["state"] == "ready", every=0.3)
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
        must("daemon", "stop", "--wait", timeout=90)
        assert "ended unexpectedly" not in shell_log()


def main():
    os.makedirs(WORK, exist_ok=True)
    read, write = os.pipe()
    screen = subprocess.Popen(["Xvfb", "-displayfd", str(write), "-screen", "0", "1280x820x24", "-extension", "GLX",
                               "-nolisten", "tcp"], pass_fds=[write], stderr=open(WORK + "/xvfb.log", "w"))
    os.close(write)
    env["DISPLAY"] = ":" + os.read(read, 16).decode().strip()
    windows = subprocess.Popen(["openbox"], env=env, stderr=open(WORK + "/openbox.log", "w"))
    try:
        test()
    finally:
        if any(not ok for _, ok in results) or not results:
            print("--- the session's logs ---")
            for line in shell_log().splitlines()[-250:]:
                print(line[:400])
        if os.path.exists(CONFIG):
            ctl("daemon", "stop", "--wait", timeout=60)
        for p in (windows, screen):
            p.send_signal(signal.SIGTERM)
            p.wait()
    failed = [name for name, ok in results if not ok]
    print(f"{len(results) - len(failed)} of {len(results)} steps passed")
    for name in failed:
        print("FAILED:", name)
    return 1 if failed or not results else 0


if __name__ == "__main__":
    sys.exit(main())
