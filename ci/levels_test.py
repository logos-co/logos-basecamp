#!/usr/bin/env python3
"""levels_test.py <names.json>: levels.py sees each fault that it is there for. Run by the flake's check `ci-workflows`."""
import copy
import datetime
import json
import pathlib
import shutil
import sys
import tempfile

import levels

FLAKE = json.loads(pathlib.Path(sys.argv[1]).read_text())
CHECKS, BUILD, NIGHTLY = (f".github/workflows/{name}.yml" for name in ("checks", "build", "nightly"))
failed = 0


def expect(what, wrong, *words):
    global failed
    good = any(all(word in line for word in words) for line in wrong) if words else not wrong
    failed += not good
    print(("PASS " if good else "FAIL ") + what + ("" if good else f": wanted {words or 'nothing'}, got {wrong}"))


def changed(path, old, new, flake=FLAKE):
    """What the check says about the workflows with one text of one file replaced."""
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        shutil.copytree(".github/workflows", root / ".github/workflows")
        shutil.copytree("ci", root / "ci")
        text = (root / path).read_text()
        assert old in text, f"{path} has no {old!r}"
        (root / path).write_text(text.replace(old, new, 1))
        return levels.check(root, flake)[0]


def without(group, system, name):
    flake = copy.deepcopy(FLAKE)
    flake[group][system].remove(name)
    return flake


same = (CHECKS, "jobs:", "jobs:")
expect("the workflows as they are", changed(*same))
expect("a name that the flake has not", changed(CHECKS, ".#unit-tests", ".#unit-test"), "job linux", "no `unit-test`", "x86_64-linux")
expect("a name that went from one system only", changed(*same, without("packages", "aarch64-darwin", "qml-tests")),
       "job macos", "no `qml-tests` on aarch64-darwin")
expect("a check that `nix build .#name` does not find", changed(CHECKS, ".#checks.${{ matrix.arch }}.state-words", ".#state-words"),
       "no `state-words`")
expect("a Windows name", changed(CHECKS, "bin-installer", "installer"), "job windows", "no `packages.x86_64-windows.installer`")
expect("a name that only the run knows", changed(CHECKS, ".#qml-tests", ".#$it"), "cannot be read")
expect("a check that no job runs", changed(CHECKS, " .#b2-e2e-test", ""), "check b2-e2e-test on aarch64-linux", "no job")
expect("a check in a comment", changed(CHECKS, "run: nix build .#bin-appimage --", "run: |\n          # nix build .#bin-appimage --"),
       "check bin-appimage on x86_64-linux", "no job")
expect("a check in a step that runs only sometimes",
       changed(CHECKS, "      - name: The AppImage\n", "      - name: The AppImage\n        if: github.ref == 'refs/heads/master'\n"),
       "check bin-appimage on x86_64-linux", "no job")
expect("a check in two jobs", changed(CHECKS, ".#bin-macos-app", ".#bin-macos-app .#qml-tests"), "check qml-tests on aarch64-darwin",
       "macos and macos-app")
expect("a job without a level", changed(CHECKS, "\n  linux-long:\n", "\n  linux-slow:\n"), "job linux-slow", "not in both")
expect("a Jenkinsfile", changed("ci/linux.Jenkinsfile", "nix.flake('bin-appimage')", "nix.flake('appimage')"), "no `appimage`")
waiting = {**levels.WAITING, ("doctests.yml", "gone-long-ago"): ""}
expect("a name that is waited for, and nothing names it", levels.check(pathlib.Path("."), FLAKE, waiting)[0], "`gone-long-ago`")
expect("a workflow that waits, and starts by itself", changed(".github/workflows/doctests.yml", "  workflow_dispatch:\n", "  push:\n"),
       "no `bin-bundle-dir-inspector`")

# The form of what a release rests on: each of these is a run that GitHub shows green, or a release behind a red check.
RELEASE_NEEDS, LONG = "  release:\n    needs: checks\n", "linux-long"
ONLY = "the gates that only a release has"
KEY = "      - name: The catalogue's key is not the test key\n        run: bash nix/catalogue/release-key.sh nix/catalogue/key.pub\n"
FLOOR = "      - name: The AppImage on Ubuntu 26.04\n"
START = "      - name: The app on a Mac without Nix\n"
FLOOR_TEST = 'scripts/linux-floor-check.sh "$app" "$RUNNER_TEMP/floor"'
START_TEST = 'python3 scripts/macos-app-check.py --as-a-person "$app" "$RUNNER_TEMP/start"'
FLOOR_RUNS, START_RUNS = "job linux-floor, what it runs", "job macos-start, what it runs"
for what, path, old, new, *words in (
    ("a last job that may be left out", CHECKS, "    if: ${{ always() }}\n", "", "job complete"),
    ("a last job that misses one", CHECKS, "appimage, linux-floor, macos,", "appimage, macos,", "job complete"),
    ("a last job that may fail", CHECKS, "    if: ${{ always() }}\n", "    if: ${{ always() }}\n    continue-on-error: true\n", "job complete"),
    ("a last job whose verdict nobody hears", CHECKS, '"$LEVEL" "$RESULTS"', '"$LEVEL" "$RESULTS" || true', "job complete, its step"),
    ("a release with a push's checks", BUILD, "&& 'full' || 'push'", "&& 'push' || 'push'", "job checks"),
    ("a release that waits for nothing", BUILD, RELEASE_NEEDS, "  release:\n", "job release"),
    ("a release after red checks", BUILD, "if: github.event_name", "if: always() && github.event_name", "job release"),
    ("a second job beside the release", BUILD, "\n  release:\n", "\n  other:\n    runs-on: x\n  release:\n", "its other jobs"),
    ("a release that does not ask for its version", BUILD, "test -s VERSION ||", "true ||", ONLY),
    ("a release that asks for it in a comment", BUILD, "test -s VERSION ||", "# test -s VERSION ||", ONLY),
    ("a release that asks for it only sometimes", BUILD, "has its version\n", "has its version\n        if: false\n", ONLY),
    ("a release with any core", BUILD, "launcher_renew.py\n", "launcher_renew.py || true\n", ONLY),
    ("a release with the test key, which may fail", BUILD, "is not the test key\n", "is not the test key\n        continue-on-error: true\n", ONLY),
    ("a release that asks for no key", BUILD, KEY, "", ONLY),
    ("a release that asks once it is out", BUILD, KEY, "      - uses: ./out\n" + KEY, ONLY),
    ("a release without the manifests' gate", CHECKS, "      - name: UTF-8 manifests, for a release\n        if: %s\n        run: %s\n" % (
        levels.RELEASE, "nix build .#packages.x86_64-windows.ucrt-gate-release --no-link -L"), "", "the gate that only a release has"),
    ("a release's tag on another commit", BUILD, "          target_commitish: ${{ github.sha }}\n", "", "the commit of the release's tag"),
    ("a job that may fail", CHECKS, "  linux:\n    needs: plan\n", "  linux:\n    needs: plan\n    continue-on-error: true\n", "job linux"),
    ("a job that waits for no plan", CHECKS, "    needs: [plan, appimage]\n", "    needs: appimage\n", "job linux-floor"),
    ("a job that goes by another one's list", CHECKS, f"outputs.{LONG} != '[]'", "outputs.windows-long != '[]'", f"job {LONG}"),
    ("a job with another one's systems", CHECKS, f"fromJSON(needs.plan.outputs.{LONG})", "fromJSON(needs.plan.outputs.windows-long)", f"job {LONG}"),
    ("a job with a list of its own", CHECKS, "${{ fromJSON(needs.plan.outputs.%s) }}" % LONG, "[{arch: x86_64-linux, runner: ubuntu-latest}]", f"job {LONG}"),
    ("a plan that hands out another list", CHECKS, "steps.plan.outputs.macos-long", "steps.plan.outputs.macos", "job plan"),
    ("a plan whose failure the pipe hides", CHECKS, "        shell: bash   # with pipefail, which GitHub's own shell has not\n", "", "step `plan`"),
    ("a step that may fail", CHECKS, "      - name: The app\n", "      - name: The app\n        continue-on-error: true\n", "step \"The app\""),
    ("a step with a shell of its own", CHECKS, "      - name: The app\n", "      - name: The app\n        shell: bash {0}\n", "step \"The app\""),
    ("a floor's test that may fail", CHECKS, FLOOR, FLOOR + "        continue-on-error: true\n", FLOOR_RUNS),
    ("a floor's test that runs only sometimes", CHECKS, FLOOR, FLOOR + "        if: false\n", FLOOR_RUNS),
    ("a floor's test in a comment", CHECKS, FLOOR_TEST, "true # " + FLOOR_TEST, FLOOR_RUNS),
    ("a floor's test whose verdict nobody hears", CHECKS, FLOOR_TEST, FLOOR_TEST + " || true", FLOOR_RUNS),
    ("a floor's test in a branch that is never taken", CHECKS, FLOOR_TEST, "if false; then " + FLOOR_TEST + "; fi", FLOOR_RUNS),
    ("a floor's test that is only said", CHECKS, FLOOR_TEST, "echo " + FLOOR_TEST, FLOOR_RUNS),
    ("a floor's test after the shell was told to go on", CHECKS, "app=$(find \"$RUNNER_TEMP/appimage\"", "set +e; app=$(find \"$RUNNER_TEMP/appimage\"", FLOOR_RUNS),
    ("a floor's test that only names the packages", CHECKS, FLOOR_TEST, "scripts/linux-floor-check.sh --packages", FLOOR_RUNS),
    ("a floor without its test", CHECKS, FLOOR_TEST + "\n", "true\n", FLOOR_RUNS),
    ("a package that the list does not name", CHECKS, '"${packages[@]}"', '"${packages[@]}" libxkbcommon-x11-0', FLOOR_RUNS),
    ("a package in a step of its own", CHECKS, FLOOR, "      - run: sudo apt-get install -y libxkbcommon-x11-0\n" + FLOOR, FLOOR_RUNS),
    ("a Mac's start that may fail", CHECKS, START, START + "        continue-on-error: true\n", START_RUNS),
    ("a Mac's start of nothing", CHECKS, "python3 scripts/macos-app-check.py", "echo", START_RUNS),
    ("a Mac's start whose verdict nobody hears", CHECKS, START_TEST, START_TEST + " || true", START_RUNS),
    ("a Mac's start in a branch that is never taken", CHECKS, START_TEST, "if false; then " + START_TEST + "; fi", START_RUNS),
    ("a Mac's start without windows and links", CHECKS, " --as-a-person", "", START_RUNS),
    ("a Mac's start that waits for no app", CHECKS, "    needs: [plan, macos-app]\n", "    needs: plan\n", "job macos-start"),
    ("a step without a name of the flake that may fail", CHECKS, "      - name: Stage the installer\n",
     "      - name: Stage the installer\n        continue-on-error: true\n", "step \"Stage the installer\"", "continue-on-error"),
    ("two systems on one machine", CHECKS, "outputs.linux-long) }}\n    runs-on: ${{ matrix.runner }}\n",
     "outputs.linux-long) }}\n    runs-on: ubuntu-latest\n", "job linux-long", "'runs-on': 'ubuntu-latest'"),
    ("a build that may fail", CHECKS, " .#catalogue-test\n", " .#catalogue-test || true\n", "besides one `nix build`", "|| true"),
    ("a build whose failure a pipe hides", CHECKS, "result-appimage -L", "result-appimage -L 2>&1 | tee build.log", "| tee build.log"),
    ("a build that builds nothing", CHECKS, "nix build .#bin-macos-app", "nix build --dry-run .#bin-macos-app", "--dry-run"),
    ("a name that is only said", CHECKS, "nix build .#bin-macos-app", "echo .#bin-macos-app", "echo"),
    ("a name that is the link's", CHECKS, "--out-link result -L", "--out-link .#symbol-gate -L", "--out-link"),
    ("a check of one system in a job of two", CHECKS, ".#checks.${{ matrix.arch }}.state-words", ".#checks.x86_64-linux.state-words",
     "`checks.x86_64-linux.state-words` is for another system than its job's, aarch64-linux"),
    ("more rights than reading", NIGHTLY, "\npermissions:\n  contents: read\n", "\n", "nightly.yml"),
    ("all secrets at once", BUILD, "      ATTIC_TOKEN_CI: ${{ secrets.ATTIC_TOKEN_CI }}\n", "", "job checks"),
    ("an action by its tag", BUILD, "action-gh-release@3bb12739c298aeb8a4eeaf626c5b8d85266b0e65", "action-gh-release@v2", "take it by its commit"),
):
    expect(what, changed(path, old, new), *words)

for level in levels.LEVELS:
    green = {job: {"result": "success" if levels.systems(job, level) else "skipped"} for job in levels.JOBS} | {"plan": {"result": "success"}}
    expect(f"level {level}, all green", levels.incomplete(level, green))
    expect(f"level {level}, a red job", levels.incomplete(level, green | {"plan": {"result": "failure"}}), "plan")
push = {job: {"result": "success" if levels.systems(job, "push") else "skipped"} for job in levels.JOBS} | {"plan": {"result": "success"}}
expect("a job that was left out", levels.incomplete("push", push | {"linux-floor": {"result": "skipped"}}), "linux-floor: skipped")
expect("a push's jobs for a release", levels.incomplete("full", push), "linux-long: skipped")

# What one job uploads and another one starts.
expect("a system that `full` has once", [] if levels.systems("macos-app", "full") == [levels.MAC] else [levels.systems("macos-app", "full")])


def with_jobs(**changes):
    """What the check says with other levels for some jobs; None: the job is gone."""
    before, levels.JOBS = levels.JOBS, {job: by for job, by in (levels.JOBS | changes).items() if by}
    try:
        return levels.check(pathlib.Path("."), FLAKE)[0]
    finally:
        levels.JOBS = before


PUSH, BOTH = {"push": [levels.MAC], "nightly": []}, {"push": [levels.MAC], "nightly": [levels.MAC]}
expect("a start at night without its app", with_jobs(**{"macos-app": PUSH}), "job macos-app", "level nightly", "macos-start waits")
expect("a job in two levels that no start asks for", with_jobs(macos=BOTH), "job macos:", "in two levels", "no job asks")
expect("a start of what no job makes", with_jobs(**{"macos-app": None}), "macos-start", "starts what macos-app uploads", "no such job")
expect("an app in two levels when its start is gone", with_jobs(**{"macos-start": None}), "job macos-app", "in two levels")

# What a push says about the last night, with a GitHub of the test's own.
NOW = datetime.datetime(2026, 1, 10, 9, tzinfo=datetime.timezone.utc)


def github(*nights):
    """Nights, the newest first: (day, the name of the last job, how it ended[, how the run ended])."""
    def get(path):
        if "/jobs" in path:
            _, name, ended, *_ = nights[int(path.split("/runs/")[1].split("/")[0])]
            return {"jobs": [{"name": "checks / linux", "conclusion": "failure"}, {"name": f"checks / complete ({name})", "conclusion": ended}]}
        return {"workflow_runs": [{"id": i, "created_at": f"2026-01-{day:02}T03:00:00Z", "head_sha": f"{day:040}", "html_url": f"url{day}",
                                   "conclusion": run[0] if run else ended} for i, (day, _, ended, *run) in enumerate(nights)]}
    return get


def unreachable(path):
    raise OSError("HTTP 502")


for what, get, *words in (
    ("a green night", github((10, "nightly", "success"), (9, "nightly", "failure"))),
    ("a red night", github((10, "nightly", "failure"), (9, "nightly", "success")), "the last night was red", "2026-01-10", "url10"),
    ("a night that somebody stopped, after a red one", github((10, "nightly", "cancelled"), (9, "nightly", "failure")),
     "the last night that came to its end was red", "url9"),
    ("a night that GitHub calls stopped, and whose last job is red", github((10, "nightly", "failure", "cancelled"), (9, "nightly", "success")),
     "somebody stopped", "ran out of time", "2026-01-10", "url10"),
    ("a run by hand of the level `push` that somebody stopped", github((10, "push", "failure", "cancelled"), (9, "nightly", "success"))),
    ("a run by hand of the level `push`, after a red night", github((10, "push", "success"), (9, "nightly", "failure")), "was red", "url9"),
    ("a full run by hand, after a red night", github((10, "full", "success"), (9, "nightly", "failure"))),
    ("no night for days", github((7, "nightly", "success")), "for 3 days", "url7"),
    ("no night at all", github(), "no night has ended yet"),
    ("a GitHub that does not answer", unreachable, "not known", "HTTP 502"),
    ("a list for an answer", lambda path: [], "not known"),
    ("a night without its day", lambda path: {"workflow_runs": [{"id": 1, "created_at": None, "conclusion": "success"}], "jobs": [
        {"name": "checks / complete (nightly)", "conclusion": "success"}]}, "not known"),
):
    said = levels.night(get, "o/r", NOW)
    expect(what, said, *words)
    if "GitHub calls stopped" in what:
        expect("the same, and it is not called red", [line for line in said if "red" in line.split()])
sys.exit(1 if failed else 0)
