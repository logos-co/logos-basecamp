#!/usr/bin/env python3
"""levels_test.py <names.json>: levels.py sees each fault that it is there for. Run by the flake's check `ci-workflows`."""
import copy
import json
import pathlib
import shutil
import sys
import tempfile

import levels

FLAKE = json.loads(pathlib.Path(sys.argv[1]).read_text())
CHECKS = ".github/workflows/checks.yml"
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

for level in levels.LEVELS:
    green = {job: {"result": "success" if levels.systems(job, level) else "skipped"} for job in levels.JOBS} | {"plan": {"result": "success"}}
    expect(f"level {level}, all green", levels.incomplete(level, green))
    expect(f"level {level}, a red job", levels.incomplete(level, green | {"plan": {"result": "failure"}}), "plan")
push = {job: {"result": "success" if levels.systems(job, "push") else "skipped"} for job in levels.JOBS} | {"plan": {"result": "success"}}
expect("a job that was left out", levels.incomplete("push", push | {"linux-floor": {"result": "skipped"}}), "linux-floor: skipped")
expect("a push's jobs for a release", levels.incomplete("full", push), "linux-long: skipped")
sys.exit(1 if failed else 0)
