"""What a start makes of a session that another package made, or the same one from another place. Run by
nix/launcher-end-test.nix, and by hand where a build sandbox has no `ps`; `b3sum` is needed.

    python3 -I launcher_renew.py <Basecamp package> <work directory>"""

import contextlib
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, HELD, WORK, Session, main, step, until, window_into   # noqa: E402

LINK_META = "/share/logos-basecamp/contracts/basecamp_shell_link_meta.json"
BUILT_INS = ("shell", "intents", "local_store", "https_fetch")
RENEWED = (*BUILT_INS, "app_manager_ui_backend", "package_manager_ui_backend")   # what a new package() gives another instance
WITH_A_STATE = ("https_fetch", "intents", "local_store")

# The core's N-1: a state that has moved, and whose new instance has not run yet, cannot move again. Once the core can do
# it, this is True, and the steps need no look at that moment any more. No release is made while it is False
# (.github/workflows/build.yml), and launcher_web_install.py is red until the core can.
MOVES_AGAIN_UNRUN = True


# The forms that a session's files have, for each number of `kStoredForms` (launcher/SessionRenewal.h): an older package
# leaves a session with a higher number alone. A form that is not in the list is new: raise the number and add its list,
# or, if the packages with the present number read that form too, add it to theirs.
STORED = {1: {"authority-state.v1", "catalog-kept.v1", "catalog.v1", "daemon-config.v1", "host-groups.v1",
              "orchestrator-state.v1", "permission-profile.v2", "permission-profile.v3", "runtime-state.v2",
              "trust-mark.v1"}}


def package(number):
    """The package with other bytes in all of its own modules, as nearly every build has them."""
    to = os.path.join(WORK, f"p{number}")
    if os.path.exists(to):
        return to
    shutil.copytree(APP, to, symlinks=True)
    libs = [p for p in glob.glob(to + "/lib/logos-core/lib*") if not os.path.islink(p)]
    assert len(libs) > 4, libs
    for lib in libs:
        if sys.platform == "darwin":
            subprocess.run(["codesign", "-f", "-s", "-", "-i", f"p{number}." + os.path.basename(lib), lib],
                           check=True, capture_output=True)
        else:
            with open(lib, "ab") as f:
                f.write(f"p{number}".encode())
    shell = next(p for p in libs if "libbasecamp_shell." in p)
    digest = subprocess.run(["b3sum", "--no-names", shell], check=True, capture_output=True, text=True).stdout.strip()
    meta = glob.glob(to + "/share/logos-basecamp/shell-digest.json")[0]
    old = json.load(open(meta))["digest"]
    for p in (meta, to + "/bin/trusted-native.list"):
        text = open(p).read()
        assert old in text, p
        with open(p, "w") as f:
            f.write(text.replace(old, digest))
    return to


def moved(app):
    to = f"{app}-{time.monotonic_ns()}"
    os.rename(app, to)
    return to


def held(session):
    with open(session.dir + "/daemon-config.cbor", "rb") as f:
        return f.read()


def decoded(b, p=0):
    """The CBOR item at `p`, and where the next one begins: maps, arrays, text, bytes, whole numbers, true and false."""
    kind, n = b[p] >> 5, b[p] & 31
    p += 1
    if n > 23 and kind != 7:
        size = 1 << (n - 24)
        n, p = int.from_bytes(b[p:p + size], "big"), p + size
    if kind in (2, 3):
        return (b[p:p + n] if kind == 2 else b[p:p + n].decode()), p + n
    if kind in (4, 5):
        items = []
        for _ in range(n * (kind - 3)):
            item, p = decoded(b, p)
            items.append(item)
        return (items if kind == 4 else dict(zip(items[::2], items[1::2]))), p
    return {0: n, 1: -1 - n, 7: n == 21}[kind], p


def configuration(session):
    return decoded(held(session))[0]


def result(session, *args):
    return json.loads(session.ctl_out("--json", *args))["result"]


def instances(session):
    """What logosd's configuration names, by the built-in's first name."""
    names = [m["instance"] for m in configuration(session)["modules"]]
    return {b: next((n for n in names if n == b or n.startswith(b + "_g")), None) for b in BUILT_INS}


def states(session):
    """The built-ins' state directories that are there."""
    names = [e["name"] for e in result(session, "state", "list")["entries"] if e["present"]]
    return sorted(n for n in names if any(n == b or n.startswith(b + "_g") for b in BUILT_INS))


def moved_unrun(session):
    """After an end: what has got a state and never had a host, with whether a start of it was accepted. The Runtime writes
    `solo_hosted` or `group_hosted` into its store before it starts or joins a host, and `intent` when it accepts a start. An
    instance's restart lock says nothing: the core makes that file together with the instance."""
    with open(session.dir + "/state/store/runtime-state.cbor", "rb") as f:
        stored = {i["instance"]: i for i in decoded(f.read())[0]["instances"]}
    moved = [stored[e["instance"]] for e in result(session, "state", "list")["entries"] if e["origin"]]
    return {i["instance"]: i["intent"] != "uninitialized" for i in moved if not i.get("solo_hosted") and not i.get("group_hosted")}


def modules(session):
    return {m["instance"]: m for m in result(session, "module", "list")["modules"]}


def same(got, want):
    assert got == want, f"{got}, and not {want}"


def until_listed(session, what, holds):
    """Waits until the Runtime's list is so; a failure prints the list that was judged. No order is promised, neither for the built-ins
    that logosd starts while the window comes, nor for the former ones that the shell removes one by one. So a step names all that it
    judges and takes none for a sign of another."""
    end = time.monotonic() + 30
    while not holds(listed := {i: m["state"] for i, m in modules(session).items()}):
        assert time.monotonic() < end, f"not in 30 s: {what}: {listed}"
        time.sleep(0.2)


def until_ready(session, *names):
    until_listed(session, f"{', '.join(names)} run", lambda listed: all(listed.get(n) == "ready" for n in names))


def until_gone(session, *names):
    until_listed(session, f"{', '.join(names)} go", lambda listed: not set(names) & set(listed))


@contextlib.contextmanager
def running(session, app):
    session.app = app
    with session.start() as s:
        assert s.exit(90) == 0, s.said()
    assert len(session.daemons()) == 1
    yield
    session.ctl("daemon", "stop", "--wait")
    session.nothing_left()


def starts(session, app, generation):
    """A whole start of this package: every built-in runs under this generation's name, with its state."""
    suffix = "" if generation == 1 else f"_g{generation}"
    with running(session, app):
        until_ready(session, *(b + suffix for b in BUILT_INS))
    same(instances(session), {b: b + suffix for b in BUILT_INS})
    same(states(session), [b + suffix for b in WITH_A_STATE])
    assert not os.path.exists(session.dir + "/basecamp-mark-next.cbor")


def logged(session):
    try:
        return open(session.dir + "/logs/launcher.log").read().splitlines()
    except FileNotFoundError:
        return []


def test():
    @step("the same package from another place, as an AppImage is each time")
    def _(session):
        app = package(9)
        starts(session, app, 1)
        before = held(session)
        starts(session, moved(app), 1)
        assert held(session) != before and app.encode() + b"/" not in held(session)
        before = os.stat(session.dir + "/daemon-config.cbor").st_mtime_ns
        starts(session, glob.glob(app + "-*")[0], 1)
        assert os.stat(session.dir + "/daemon-config.cbor").st_mtime_ns == before, "written again for nothing"
        same(logged(session), [])

    @step("the number of the stored forms goes with what a session holds")
    def _(session):
        starts(session, APP, 1)
        number = decoded(open(session.dir + "/basecamp-mark.cbor", "rb").read())[0]["stored_forms"]
        files = [os.path.join(d, f) for d, _, names in os.walk(session.dir + "/state") for f in names]
        there = b"\n".join(open(f, "rb").read() for f in files) + held(session)
        forms = {m.decode() for m in re.findall(rb"logos-core-nim\.([a-z-]+\.v\d+)", there)}
        assert "runtime-state.v2" in forms and not forms - STORED[number], forms - STORED[number]
        # The built-ins keep nothing in their own directories today. What they come to keep there has a form too.
        assert not [f for f in files if re.search(r"/state/modules/(intents|local_store|shell|https_fetch)/", f)], files

    @step("three packages in a row, then the first again; what the person set stays")
    def _(session):
        starts(session, APP, 1)
        session.ctl("daemon", "config", "set-runtime", "--shutdown-grace-ms", "9000")
        for n, app in ((2, package(2)), (3, package(3)), (4, APP)):
            starts(session, app, n)
            assert configuration(session)["runtime"]["shutdown_grace_ms"] == 9000
            log = logged(session)
            assert sum("Updated to " in line for line in log) == n - 1, log
        assert len(os.listdir(session.dir + "/former-configurations")) == 1
        starts(session, APP, 4)

    @step("an app's grant goes over to the present shell, and what the person revoked stays revoked")
    def _(session):
        # lcn_call issues it as it does for an installed app. The holder is one that no update renames.
        holder = "package_manager"
        with open(APP + "/share/logos-basecamp/contracts/consent_prompt.root") as f:
            contract = f.read().strip()

        def grants():
            """(status, id) by the provider record that the grant names."""
            listed = result(session, "grant", "list", "--target", holder)["grants"]
            return {s["providers"][0]["provider"]: (g["status"], g["grant_id"])
                    for g in listed for s in g["scopes"] if "providers" in s}

        def status():
            return {p: s for p, (s, _) in grants().items()}

        with running(session, APP):
            first = modules(session)["shell"]["provider"]["provider"]
            session.ctl("grant", "issue", "--target", holder, "--contract", contract, "--provider", "shell",
                        *(a for one in ("establish-route", "renew-route", "call") for a in ("--action", one)))
            same(status(), {first: "active"})
        with running(session, package(2)):
            second = modules(session)["shell_g2"]["provider"]["provider"]
            until(30, "the grant goes over", lambda: status() == {first: "revoked", second: "active"}, every=0.5)
            until_gone(session, *RENEWED)   # only then may the next step be judged
            session.ctl("grant", "revoke", grants()[second][1])
        with running(session, package(3)):
            until_gone(session, *(b + "_g2" for b in RENEWED))   # after the grants
            same(status(), {first: "revoked", second: "revoked"})

    def before_set(session):
        with session.start(HOLD="set", HOLD_S=60) as s:
            s.held()
            session.killed(s)

    def after_set(session):
        with session.start(AFTER="set") as s:
            s.held()
            session.killed(s)

    @step("what the person set on a built-in part goes over, and what a package does not take is left out")
    def _(session):
        def value(instance, key="confirm_requesters"):
            of = next(m for m in configuration(session)["modules"] if m["instance"] == instance)
            return decoded(of["provisioned_configuration"])[0].get(key)

        def permissions(instance):
            """The first ones that the file gives; None: logosd's own."""
            return next(([p["permission"] for p in e["permissions"]] for e in configuration(session)["permissions"]["initial"]
                         if e.get("instance") == instance), None)

        def left_out():
            path = session.dir + "/basecamp-mark-next.cbor"
            with open(path if os.path.exists(path) else session.dir + "/basecamp-mark.cbor", "rb") as f:
                return [(x["built_in"], x["name"]) for x in decoded(f.read())[0].get("left_out", [])]

        mine = "the_backend_of_an_app_that_the_person_trusts"
        # While logosd runs, and in the file: nobody changes `intents` online (G1459).
        with running(session, APP):
            assert value("shell", "window_width") is None
            session.ctl("config", "stage", "shell", "--patch-json", '{"window_width": 1111}')
            # Of one that has never run: a state cannot move twice to a part that does not start (N-1).
            session.ctl("permissions", "set", "app_manager_ui_backend", "--clear")
        own = value("intents")
        assert "app_manager_ui_backend" in own, own
        session.ctl("daemon", "config", "module-config", "intents",
                    "--patch-json", json.dumps({"confirm_requesters": sorted([*own, mine])}))
        for n in (2, 3):
            starts(session, package(n), n)
            same(sorted(value(f"intents_g{n}")), sorted([f"{b}_g{n}" for b in own] + [mine]))
            same(permissions(f"app_manager_ui_backend_g{n}"), [])
            same(value(f"shell_g{n}", "window_width"), 1111)
            log = logged(session)
            assert any("Kept as it was set: the permission logos-core-nim.host-ambient of app_manager_ui_backend, the setting "
                       "confirm_requesters of intents, the setting window_width of shell" in line for line in log[-4:]), log
        with running(session, package(3)):   # and that is what the Runtime has
            assert '"permissions":[]' in session.ctl_out("--json", "permissions", "get", "app_manager_ui_backend_g3").replace(" ", ""), session.told
            now = decoded(bytes.fromhex(result(session, "config", "get", "shell_g3")["state"]["current"]["value"]))[0]
            assert now["window_width"] == 1111, now
        # A package that takes shorter names only. Its module would not start with that, so the start ends before.
        session.app = package(4)
        cddl = os.path.join(WORK, "shorter.cddl")
        with open(cddl, "w") as f:
            f.write("intents_config.config = {\n  presenter: tstr .size (1..128),\n  confirm_requesters: [* tstr .size (1..32)],\n"
                    "  ? restricted_intents: [* intents_config.restriction],\n}\n"
                    "intents_config.restriction = {\n  intent: tstr .size (1..128),\n  requesters: [* tstr .size (1..128)],\n}\n")
        declaration = session.app + "/lib/logos-core/logos_intents_module.configuration-declaration.cbor"
        os.remove(declaration)
        session.ctl("schema", "config-decl", "--cddl", cddl, "--root", "intents_config.config", "--out", declaration)
        after_set(session)
        until(10, "nothing runs", lambda: not session.daemons())
        same(sorted(value("intents_g4")), sorted(f"{b}_g4" for b in own))
        same((permissions("app_manager_ui_backend_g4"), left_out()), ([], [("intents", "confirm_requesters")]))
        # The next one takes them again. No state has moved yet, so what has one keeps the name that waits for it.
        with running(session, package(5)):
            until_ready(session, "shell_g5", "intents_g4", "local_store_g4")
        same(states(session), [b + "_g4" for b in WITH_A_STATE])
        same((mine in value("intents_g4"), left_out()), (True, []))

    @step("a value that no start takes keeps nothing else out, and nothing that the person set")
    def _(session):
        def shells(instance):
            return decoded(next(m for m in configuration(session)["modules"] if m["instance"] == instance)["provisioned_configuration"])[0]

        with running(session, APP):
            session.ctl("config", "stage", "shell", "--patch-json", '{"window_width": 1111}')
            session.ctl("permissions", "set", "https_fetch", "--clear")
        # logosctl does not write such a value, so it goes into the file past it.
        session.ctl("daemon", "config", "module-config", "shell", "--patch-json", '{"window_height": 777}')
        assert held(session).count(b"window_height\x19") == 1
        with open(session.dir + "/daemon-config.cbor", "r+b") as f:
            f.seek(held(session).index(b"window_height\x19"))
            f.write(b"window_heighx")
        given = {i["instance"]: i["provided"] for i in result(session, "state", "show")["instances"]}
        assert given["shell"]["status"] == "refused" and given["shell"]["refusal"], given
        with running(session, package(2)):
            until_ready(session, "shell_g2", "intents_g2", "local_store_g2")
            assert '"permissions":[]' in session.ctl_out("--json", "permissions", "get", "https_fetch_g2").replace(" ", ""), session.told
        now = shells("shell_g2")
        assert now["window_width"] == 1111 and not [k for k in now if k.startswith("window_h")], now
        said = logged(session)[-6:]
        assert any("Left out" in line and "the setting window_heighx of shell" in line for line in said), said
        assert any("Kept as it was set" in line and "the setting window_width of shell" in line and "of https_fetch" in line for line in said), said

    def as_logosd_starts(session):   # no state has moved
        with session.start() as s:
            until(20, "logosd starts", session.daemons, every=0.001)
            session.killed(s)

    def once_logosd_answers(session):   # the states have moved, and what has them runs
        with session.start(HOLD="wait_window", HOLD_S=60) as s:
            s.held()
            session.daemon()
            until(20, "all run", lambda: all(modules(session)[b + "_g2"]["state"] == "ready" for b in WITH_A_STATE))
            session.killed(s)

    def with_states_moved_and_unrun(session):
        with session.start() as s:
            until(20, "a state moves", lambda: os.path.exists(session.dir + "/state/modules/local_store_g2"), every=0.001)
            session.killed(s)

    def ended(session, end):
        """A whole start of the first package, then one of the second that ends so. logosd does not wait for this test:
        where the end came on the wrong side of N-1's moment, another session is taken."""
        for n in range(20):
            at = session if n == 0 else Session(f"{os.path.basename(session.dir)}-{n}")
            starts(at, APP, 1)
            before = held(at)
            at.app = package(2)
            end(at)
            until(10, "nothing runs", lambda: not at.daemons())
            unrun = moved_unrun(at)
            if bool(unrun) if end is with_states_moved_and_unrun else MOVES_AGAIN_UNRUN or not unrun:
                if unrun:
                    print(f"   session {n + 1}, moved and never hosted:",
                          ", ".join(f"{i} ({'start accepted' if accepted else 'no start accepted'})" for i, accepted in sorted(unrun.items())))
                return at, before
        raise AssertionError("twenty starts, and none ended at this moment")

    ends = [(before_set, False), (after_set, True), (as_logosd_starts, True), (once_logosd_answers, True)]
    if MOVES_AGAIN_UNRUN:
        ends.append((with_states_moved_and_unrun, True))
    else:
        print("== an update that ends with states moved and unrun: skipped, N-1 of the core's next round")
    for end, wrote in ends:
        for then, app in (("the same package", 2), ("the one before it", 1), ("a third one", 3)):
            @step(f"an update that ends {end.__name__.replace('_', ' ')}, then a start of {then}")
            def _(session, end=end, wrote=wrote, then=app):
                session, before = ended(session, end)
                assert (held(session) != before) == wrote
                session.app = APP if then == 1 else package(then)
                with session.start() as s:
                    assert s.exit(90) == 0, s.said()
                session.ctl("daemon", "stop", "--wait")
                session.nothing_left()
                # The state is where the running name is, and under that one alone.
                now = instances(session)
                same(states(session), [now[b] for b in WITH_A_STATE])

    def marked(session, part):
        """The directories that have what this test put into the part's state."""
        root = session.dir + "/state/modules"
        paths = [(name, f"{root}/{name}/of-the-test") for name in sorted(os.listdir(root))]
        return [name for name, path in paths if os.path.exists(path) and open(path).read() == part]

    def ends_with_all_renamings_owed(session, n):
        """A start of package `n` that ends with all moves recorded and no directory renamed. logosd leaves no time to end it there, so
        it is ended after the last renaming, and the directories get back the names that they had."""
        session.app = package(n)
        root = session.dir + "/state/modules/"
        with session.start() as s:
            until(40, "all states moved", lambda: all(os.path.exists(f"{root}{b}_g{n}") for b in WITH_A_STATE), every=0.001)
            session.killed(s)
        until(10, "nothing runs", lambda: not session.daemons())
        for b in WITH_A_STATE:
            os.rename(f"{root}{b}_g{n}", root + (b if n == 2 else f"{b}_g{n - 1}"))

    for between, then, app in ((1, "the same package", 2), (1, "the one before it", 1), (1, "a third one", 3), (2, "a fourth one", 4)):
        @step(f"{'an update that ends' if between == 1 else 'two updates that end'} between the record of the moves and the renaming, then a start of {then}")
        def _(session, between=between, app=app):
            starts(session, APP, 1)
            for b in WITH_A_STATE:
                with open(f"{session.dir}/state/modules/{b}/of-the-test", "w") as f:
                    f.write(b)
            for n in range(2, 2 + between):
                ends_with_all_renamings_owed(session, n)
            session.app = APP if app == 1 else package(app)
            with session.start() as s:
                assert s.exit(90) == 0, s.said()
            session.ctl("daemon", "stop", "--wait")
            session.nothing_left()
            now = instances(session)
            same({b: marked(session, b) for b in WITH_A_STATE}, {b: [now[b]] for b in WITH_A_STATE})
            same(states(session), [now[b] for b in WITH_A_STATE])

    @step("logosd refuses the new configuration: the former one is back")
    def _(session):
        starts(session, APP, 1)
        before = held(session)
        session.app = package(2)
        os.rename(session.app + "/bin/logosd", session.app + "/bin/logosd.real")
        with open(session.app + "/bin/logosd", "w") as f:
            f.write("#!/bin/sh\necho refused by the test\nexit 1\n")
        os.chmod(session.app + "/bin/logosd", 0o755)
        with session.start() as s:
            assert s.exit(30) == 1 and "former configuration again" in s.said(), s.said()
        assert held(session) == before
        os.replace(session.app + "/bin/logosd.real", session.app + "/bin/logosd")
        starts(session, APP, 1)
        starts(session, package(2), 2)

    @step("a state that is nowhere: the start stops, until the person gives it up")
    def _(session):
        starts(session, APP, 1)
        session.app = package(2)
        after_set(session)
        until(10, "nothing runs", lambda: not session.daemons())
        shutil.rmtree(session.dir + "/state/modules/intents")
        before = held(session)
        session.app = package(3)
        with session.start() as s:
            assert s.exit(30) == 1 and "--start-fresh intents" in s.said(), s.said()
        assert held(session) == before and not session.daemons()
        with session.start_with("--start-fresh", "intents") as s:
            assert s.exit(90) == 0, s.said()
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    @step("a session that a newer package has used: an older one leaves it alone")
    def _(session):
        starts(session, APP, 1)
        path = session.dir + "/basecamp-mark.cbor"
        mark = open(path, "rb").read()
        assert mark.count(b"stored_forms\x01") == 1
        with open(path, "wb") as f:
            f.write(mark.replace(b"stored_forms\x01", b"stored_forms\x02"))
        before = held(session)
        session.app = package(2)
        shown = os.path.join(WORK, "shown")
        more = window_into(session.app, shown)   # who clicked an icon gets it in a window
        with session.start(**more) as s:
            assert s.exit(30) == 1 and "newer Logos Basecamp" in s.said(), s.said()
            if more:
                title, text = open(shown).read().split("\n", 1)
                assert title == "Logos Basecamp could not start" and text in s.said(), (title, text)
        assert held(session) == before and not session.daemons()

    @step("two starts of a new package at once: one renews, and both end well")
    def _(session):
        starts(session, APP, 1)
        session.app = package(2)
        with session.start(HOLD="set", HOLD_S=2) as first:
            first.held()
            with session.start() as second:
                assert second.exit(90) == 0, second.said()
            assert first.exit(90) == 0, first.said()
        running_now, log = session.daemons(), logged(session)
        assert len(running_now) == len(log) == 1, (running_now, log)
        session.ctl("daemon", "stop", "--wait")
        session.nothing_left()

    def runs(session, app, **more):
        session.app = app
        with session.start(**more) as s:
            assert s.exit(90) == 0, s.said()
        return held(session), session.daemons()

    @step("another package while the session runs: its window says so, and nothing is written")
    def _(session):
        before = runs(session, APP)
        same = moved(shutil.copytree(APP, os.path.join(WORK, "same"), symlinks=True))
        # Where the running shell cannot show it, the launcher says it itself.
        for app, more, said in ((same, {"REFUSE": "other_version_started"}, 0), (package(8), {}, 0),
                                (package(8), {"REFUSE": "other_version_started"}, 1)):
            assert runs(session, app, **more) == before
            log = logged(session)
            assert sum("Another version" in line for line in log) == said, log
        root = json.load(open(APP + LINK_META))["contract_root"]
        assert result(session, "call", "basecamp_shell", "--instance", "shell", "--contract", root, "other_version_started",
                      "version=0.8.0") == {"shown": True}
        assert result(session, "call", "basecamp_shell", "--instance", "shell", "--contract", root, "session_renewed",
                      "version=0.8.0", "parts=4") == {"shown": True}

    @step("another package right after the person quit: it waits for the end, and renews")
    def _(session):
        for n, app in ((1, APP), (2, package(2)), (3, package(3))):
            runs(session, app, HOLD="session_renewed", HOLD_S=0)
            assert instances(session)["shell"] == ("shell" if n == 1 else f"shell_g{n}")
            assert os.path.exists(HELD) == (n > 1)   # its window says what was renewed
            session.ctl("daemon", "stop")
        until(20, "nothing runs", lambda: not session.daemons())

    @step("a shell from before the marks: it is reached by the link contract of that time, or named")
    def _(session):
        before = runs(session, APP)
        for mark in glob.glob(session.dir + "/basecamp-mark*.cbor"):
            os.remove(mark)
        assert runs(session, APP) == before   # by its own contract
        meta = moved(shutil.copytree(APP, os.path.join(WORK, "other-contract"), symlinks=True)) + LINK_META
        text = open(meta).read()
        with open(meta, "w") as f:
            f.write(text.replace(json.loads(text)["contract_root"], "1" * 64))
        session.app = meta.removesuffix(LINK_META)
        with session.start() as s:
            assert s.exit(30) == 1 and "that this one cannot reach" in s.said(), s.said()
        with open(meta, "w") as f:   # and now the running shell's contract is that of the time before the marks
            f.write(text.replace(json.loads(text)["unmarked_root"], "2" * 64)
                    .replace(json.loads(text)["contract_root"], "1" * 64).replace("2" * 64, json.loads(text)["contract_root"]))
        with session.start() as s:
            assert s.exit(30) == 0, s.said()
        assert (held(session), session.daemons()) == before


if __name__ == "__main__":
    sys.exit(main(test))
