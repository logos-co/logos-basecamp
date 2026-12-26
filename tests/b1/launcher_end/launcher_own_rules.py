"""The person's own access rules (`own-changes` in the session's folder) at each start, with the parts of Basecamp alone:
nothing here installs an app. Run by nix/launcher-end-test.nix, and by hand on macOS; `b3sum` is needed.

    python3 -I launcher_own_rules.py <Basecamp package> <work directory>"""

import contextlib
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from launcher_end import APP, USER, main, step, until   # noqa: E402
from launcher_renew import configuration, decoded, held, logged, package, running, starts   # noqa: E402

RULE = "policy add-rule"
CALLS = "--action=call --contract=intents_module --method=cancel_intent"
FORBID = f"{RULE} --kind=deny --subject-module=app_manager_ui_backend {CALLS}"
OF_A_PART = f"{RULE} --kind=deny --subject-instance=local_store {CALLS}"
ALLOW = f"{RULE} --kind=allow --subject-module=package_manager_ui_backend {CALLS}"
DESCRIPTION = APP + "/lib/logos-core/logos_intents_module.lcnbd"


def path(session, name="own-changes"):
    return f"{session.dir}/{name}"


def write(session, *lines, mode=0o600):
    with open(path(session), "w") as f:
        f.write("".join(line + "\n" for line in lines))
    os.chmod(path(session), mode)


def written(session):
    """The lines that are no comment."""
    if not os.path.exists(path(session)):
        return []
    with open(path(session)) as f:
        return [line for line in f.read().splitlines() if line and not line.startswith("#")]


def rules(session):
    return configuration(session)["policy"]["rules"]


def beside(session, before):
    """The rules that the configuration has now and did not have in `before`."""
    return [r for r in rules(session) if r not in before]


def facts(session):
    with open(path(session, "own-changes-state.cbor"), "rb") as f:
        assert os.fstat(f.fileno()).st_mode & 0o777 == 0o600
        return decoded(f.read())[0]


def by_hand(session, line):
    """As somebody sets it who does not know own-changes."""
    session.ctl(*line.replace("--contract=intents_module", f"--contract=@{DESCRIPTION}").split(),
                "--file", session.dir + "/daemon-config.cbor")


def told():
    try:
        with open(USER + "/own-rules.ini") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def refused(session, app, *words):
    """The start stops, says these words, and nothing is changed."""
    before = held(session), written(session)
    session.app = app
    with session.start() as s:
        assert s.exit(60) == 1, s.said()
        assert all(w in s.said() for w in words), s.said()
    assert (held(session), written(session)) == before and not session.daemons()


def test():
    @step("a line holds from the next start on, goes along with an update, and # takes it away")
    def _(session):
        starts(session, APP, 1)
        packaged = rules(session)
        write(session, "# mine", FORBID, "", OF_A_PART)
        with running(session, APP):
            now = beside(session, packaged)
            assert [r["kind"] for r in now] == ["deny", "deny"], now
            assert now[1]["subject"]["instances"] == ["local_store"], now
            shown = session.ctl_out("--json", "policy", "show")
            assert shown.count("app_manager_ui_backend") > 0 and shown.count('"deny"') >= 2, shown[:2000]
        assert len(rules(session)) == len(packaged) + 2
        written_at = os.stat(path(session)).st_mtime_ns
        starts(session, package(2), 2)
        now = [r for r in rules(session) if r["kind"] == "deny" and r["subject"].get("instances") == ["local_store_g2"]]
        assert len(now) == 1 and len(rules(session)) == len(packaged) + 2, rules(session)
        assert os.stat(path(session)).st_mtime_ns == written_at, "the person's file was written"
        write(session, "# mine", "#" + FORBID, "", "#" + OF_A_PART)
        starts(session, package(2), 2)
        assert len(rules(session)) == len(packaged), beside(session, packaged)
        assert facts(session)["denied"] == {}, facts(session)

    @step("a typing mistake stops the start, by its line and file, and nothing is changed")
    def _(session):
        starts(session, APP, 1)
        for line, word in ((FORBID.replace("app_manager_ui_backend", "app_manger_ui_backend"), "app_manger_ui_backend"),
                           (FORBID.replace("cancel_intent", "cancel_intents"), "cancel_intents"),
                           (FORBID.replace("--subject-module", "--subjct-module"), "word 4 is no option"),
                           (FORBID.replace("--action=call ", ""), "action"),
                           ("open the door", "line 2")):
            write(session, OF_A_PART, line)
            refused(session, APP, "own-changes", "line 2", word)
            assert facts(session)["denied"] == {}
        write(session, OF_A_PART, "#" + FORBID)
        starts(session, APP, 1)

    @step("a file that others can write is not read, and the start stops")
    def _(session):
        starts(session, APP, 1)
        write(session, FORBID, mode=0o622)
        refused(session, APP, path(session))
        os.remove(path(session))
        os.symlink("/dev/null", path(session))
        refused(session, APP, path(session))
        os.remove(path(session))
        starts(session, APP, 1)

    def taken_over(session, packaged, app, generation):
        """A deny that was set by hand holds after this start, and stands in the file as the one line."""
        starts(session, app, generation)
        assert len(written(session)) == 1 and "--kind deny" in written(session)[0], written(session)
        with open(path(session)) as f:
            assert "# taken over by Logos Basecamp" in f.read()
        denies = [r for r in rules(session) if r["kind"] == "deny" and r not in packaged
                  and r["subject"].get("modules") == ["app_manager_ui_backend"]]
        assert len(denies) == 1, denies

    @step("what somebody set with logosctl: a deny is taken over and stays, an allow goes and is told")
    def _(session):
        starts(session, APP, 1)
        packaged = rules(session)
        with contextlib.suppress(FileNotFoundError):
            os.remove(USER + "/own-rules.ini")
        by_hand(session, FORBID)
        by_hand(session, ALLOW)
        assert len(beside(session, packaged)) == 2
        taken_over(session, packaged, APP, 1)
        assert not [r for r in beside(session, packaged) if r["kind"] != "deny"], beside(session, packaged)
        said = "\n".join(logged(session))
        assert "It is in own-changes now and holds" in said and "--kind allow" in said, said
        assert told(), "the shell told nothing"
        lines, before = len(logged(session)), told()
        starts(session, APP, 1)
        assert len(logged(session)) == lines and told() != before, logged(session)[lines:]   # another start, and no news
        taken_over(session, packaged, package(2), 2)
        taken_over(session, packaged, package(3), 3)
        write(session, *("#" + line for line in written(session)))
        starts(session, package(3), 3)
        assert len(rules(session)) == len(packaged)
        # The allow comes back by the line that the log gave.
        write(session, next(line.strip() for line in said.splitlines() if "--kind allow" in line))
        starts(session, package(3), 3)
        assert len(rules(session)) == len(packaged) + 1

    @step("a rule of Basecamp's that somebody took out is there again, and the log has the line that forbids it")
    def _(session):
        starts(session, APP, 1)
        packaged = rules(session)
        n = next(i for i, r in enumerate(packaged) if r["kind"] == "allow" and r["subject"].get("instances"))
        session.ctl("policy", "remove-rule", "--file", session.dir + "/daemon-config.cbor", "--index", str(n))
        assert len(rules(session)) == len(packaged) - 1
        starts(session, APP, 1)
        assert packaged[n] in rules(session) and len(rules(session)) == len(packaged), beside(session, packaged)
        said = "\n".join(logged(session))
        assert "is there again" in said and "--kind deny" in said, said
        write(session, next(line.strip() for line in said.splitlines() if "--kind deny" in line))
        lines = len(logged(session))
        starts(session, APP, 1)
        assert [r["kind"] for r in beside(session, packaged)] == ["deny"] and len(logged(session)) == lines, logged(session)[lines:]

    @step("a session from before the marks: the person's deny holds, and Basecamp's own one is not taken over")
    def _(session):
        starts(session, APP, 1)
        packaged = rules(session)
        by_hand(session, FORBID)
        for mark in glob.glob(session.dir + "/basecamp-mark*.cbor"):
            os.remove(mark)
        taken_over(session, packaged, APP, 1)
        taken_over(session, packaged, APP, 1)
        taken_over(session, packaged, package(2), 2)

    for word in ("HOLD", "AFTER"):
        @step(f"a new line, and the start ends {'before' if word == 'HOLD' else 'after'} the configuration is set")
        def _(session, word=word):
            starts(session, APP, 1)
            packaged = rules(session)
            write(session, FORBID)
            session.app = package(2)
            with session.start(**{word: "set", "HOLD_S": 60}) as s:
                s.held()
                assert not session.daemons()
                session.killed(s)
            assert len(rules(session)) == len(packaged) + (word == "AFTER")
            starts(session, package(2), 2)
            assert len(rules(session)) == len(packaged) + 1

    @step("without its reader the start goes on, says so, and the person's deny stays")
    def _(session):
        starts(session, APP, 1)
        packaged = rules(session)
        by_hand(session, FORBID)
        app = package(7)
        os.rename(app + "/bin/own-rules-reader", app + "/bin/own-rules-reader.away")
        try:
            write(session, OF_A_PART)
            starts(session, app, 2)
            starts(session, app, 2)
        finally:
            os.rename(app + "/bin/own-rules-reader.away", app + "/bin/own-rules-reader")
        assert len(rules(session)) == len(packaged) + 1, beside(session, packaged)
        assert any("own-changes is not read" in line for line in logged(session)), logged(session)


if __name__ == "__main__":
    sys.exit(main(test))
