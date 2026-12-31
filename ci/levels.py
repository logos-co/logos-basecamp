#!/usr/bin/env python3
"""The levels of CI, and whether the workflows still fit the flake.

usage: levels.py plan <level>                 the jobs of a level, as lines for $GITHUB_OUTPUT
       levels.py complete <level> <results>   fails unless every job of the level is green (results: toJSON(needs))
       levels.py night <owner/repository>     warns when the last night on master was red or stopped, or none has ended for two days; never
                                              fails
       levels.py check <names.json>           fails when a workflow names something that the flake has not, when a check runs in no
                                              level or in two, or when a job that a release rests on has another form than here
                                              (nix/ci-workflows.nix, the flake's check `ci-workflows`)

Levels: `push` (a push to master, a pull request), `nightly` (what push leaves out, every night), `full` (both: a release).
"""
import datetime
import itertools
import json
import pathlib
import re
import subprocess
import sys

X86, ARM, MAC = "x86_64-linux", "aarch64-linux", "aarch64-darwin"
RUNNERS = {X86: "ubuntu-latest", ARM: "ubuntu-24.04-arm", MAC: "macos-latest"}
FLOOR = {X86: "ubuntu-26.04", ARM: "ubuntu-26.04-arm"}   # the Linux floor itself [G1202]

# Every job of checks.yml but `plan` and `complete`: at which level it runs on which system. A job has each system at one level, unless
# it makes what a job of the other level starts.
JOBS = {
    "linux":        {"push": [X86], "nightly": [ARM]},   # with one test of the whole program in Form B, the form of macOS and Windows
    "linux-long":   {"push": [], "nightly": [X86, ARM]},
    "appimage":     {"push": [X86], "nightly": [ARM]},
    "linux-floor":  {"push": [X86], "nightly": [ARM]},
    "macos":        {"push": [MAC], "nightly": []},
    "macos-long":   {"push": [], "nightly": [MAC]},
    "macos-app":    {"push": [MAC], "nightly": [MAC]},
    "macos-start":  {"push": [], "nightly": [MAC]},
    "windows":      {"push": [X86], "nightly": []},   # cross-built on Linux
    "windows-long": {"push": [], "nightly": [X86]},
}
# The jobs that start what another one uploads, on a machine without Nix: the other one, which therefore runs at each level where they
# do, and each step of theirs that runs something, whole. A test with one word more can be green whatever it finds, and the floor's
# script takes the packages from the list, so a step that brings another one would hide that the list misses it.
STARTS = {
    "linux-floor": ("appimage", [
        {"name": "What the start check needs from the runner, and the list's packages",
         "run": "mapfile -t packages < <(scripts/linux-floor-check.sh --packages)\n"
                "sudo apt-get update\n"
                'sudo apt-get install -y --no-install-recommends "${packages[@]}"\n'},
        {"name": "The AppImage on Ubuntu 26.04",
         "run": "app=$(find \"$RUNNER_TEMP/appimage\" -name '*.AppImage' -type f -print -quit)\n"
                'HOST_FILES="$RUNNER_TEMP/floor/host-files.txt" scripts/linux-floor-check.sh "$app" "$RUNNER_TEMP/floor"\n'
                'cat "$RUNNER_TEMP/floor/host-files.txt"\n'}]),
    "macos-start": ("macos-app", [
        {"name": "The app on a Mac without Nix",
         "run": "app=$(find \"$RUNNER_TEMP/app\" -name '*.app.tar.gz' -type f -print -quit)\n"
                'python3 scripts/macos-app-check.py --as-a-person "$app" "$RUNNER_TEMP/start"\n'}]),
}
LEVELS = {"push": ["push"], "nightly": ["nightly"], "full": ["push", "nightly"]}

# Names that a workflow waits for, with the reason. Such a workflow may be started by hand only.
WAITING = {
    ("doctests.yml", "bin-bundle-dir-inspector"): "the doc-tests' bundle, gone with the port (docs/decisions.md, G1202)",
}


def systems(job, level):
    return list(dict.fromkeys(s for part in LEVELS[level] for s in JOBS[job][part]))   # `full` has a system once


def matrix(job, level):
    runners = FLOOR if job == "linux-floor" else RUNNERS
    return [{"arch": s, "runner": runners[s]} for s in systems(job, level)]


def plan(level):
    # A matrix may not be empty, so a job without one does not start: `if: needs.plan.outputs.<job> != '[]'`.
    return "".join(f"{job}={json.dumps(matrix(job, level))}\n" for job in JOBS)


def incomplete(level, results):
    """GitHub counts a skipped job as green, so each job is held against the plan."""
    wrong = []
    for job in JOBS:
        want = "success" if systems(job, level) else "skipped"
        got = results.get(job, {}).get("result", "not there")
        if got != want:
            wrong.append(f"{job}: {got}, and level {level} wants {want}")
    if results.get("plan", {}).get("result") != "success":
        wrong.append("plan: not green")
    return wrong


def night_faults(get, repository, now):
    """What is wrong with the nights, in words. `get` asks GitHub's API."""
    runs = get(f"repos/{repository}/actions/workflows/nightly.yml/runs?branch=master&status=completed&per_page=10")["workflow_runs"]
    stopped = []
    for run in runs:   # the newest first; one of the level `push` was no night
        for job in get(f"repos/{repository}/actions/runs/{run['id']}/jobs?per_page=50")["jobs"]:
            if job["name"] not in ("checks / complete (nightly)", "checks / complete (full)"):
                continue
            of = f"of {run['created_at'][:10]}, on {run['head_sha'][:8]}: {run['html_url']}"
            if run["conclusion"] == "cancelled":   # so GitHub ends a run whose jobs ran out of time, too. The night before it is judged.
                stopped = stopped or [f"somebody stopped the last night, or a job of it ran out of time, {of}"]
            elif job["conclusion"] in ("success", "failure"):
                age = now - datetime.datetime.fromisoformat(run["created_at"].replace("Z", "+00:00"))
                last = "the last night that came to its end" if stopped else "the last night"
                return stopped + ([f"{last} was red, {of}"] if job["conclusion"] == "failure" else []) + \
                    ([f"no night has ended for {age.days} days; the last one is {of}"] if age.days >= 2 else [])
    return stopped + ["no night has ended yet"]


def ask_github(path):
    done = subprocess.run(["gh", "api", path], capture_output=True, text=True, timeout=20)   # eleven of these fit into the job's time
    if done.returncode:
        raise OSError(" ".join(done.stderr.split())[:200])
    return json.loads(done.stdout)


def night(get, repository, now):
    try:
        return night_faults(get, repository, now)
    except Exception as e:   # whatever GitHub says, the push goes on
        return [f"the last night is not known: {e}"]


# ── the workflows against the flake ─────────────────────────────────────────

# `.#name` and `github:logos-co/logos-basecamp[/rev]#name`: this flake. Another flake's names are not ours to judge.
OURS = re.compile(r"(?:(?<![\w./:-])\.|github:logos-co/logos-basecamp(?:/[^\s\"'#]*|\$\{[^}]*\})?)"
                  r"\#([^\s\"';|)]*)")
READABLE = re.compile(r"[A-Za-z0-9_.-]+")


def filled(text, row):
    """A text with what the matrix puts in."""
    return re.sub(r"\$\{\{\s*matrix\.([\w-]+)\s*\}\}", lambda m: str(row.get(m[1], "")), text)


def commands(script):
    """A step's script without its comments."""
    return re.sub(r"(?m)(^|\s)#.*$", r"\1", script)


def runs_on(name, job_id, job):
    """The systems that a job runs on, each with what its matrix says."""
    if name == "checks.yml" and job_id in JOBS:
        return [(row["arch"], row) for row in matrix(job_id, "full")]
    table = (job.get("strategy") or {}).get("matrix")
    rows = isinstance(table, dict) and (table.get("include") or [dict(zip(table, row)) for row in itertools.product(*table.values())])
    found = []
    # A matrix that only the run knows has no system here, so that no name in such a job counts as there.
    for row in rows if isinstance(rows, list) else [{}]:
        label = filled(str(job.get("runs-on")), row)
        system = MAC if label.startswith("macos") else ARM if label.endswith("-arm") else X86 if label.startswith("ubuntu") else None
        found.append((system, row))
    return found


def names_in(step, row):
    """The names of this flake that a step builds or runs, and those that nobody can read before it runs."""
    script = filled(commands(step.get("run") or ""), row)
    lists = {m[1]: m[2].split() for m in re.finditer(r"(?m)^\s*(\w+)=\(([^)]*)\)", script)}
    loops = {m[1]: m[2] for m in re.finditer(r'for (\w+) in "\$\{(\w+)\[@\]\}"', script)}
    for found in OURS.finditer(script):
        name = found[1]
        variable = re.fullmatch(r"\$\{?(\w+)\}?", name)
        if variable and loops.get(variable[1]) in lists:   # for o in "${outs[@]}"; do nix build .#$o
            yield from ((n, True) for n in lists[loops[variable[1]]])
        else:
            yield name, bool(READABLE.fullmatch(name))


def in_flake(name, system, flake):
    """As `nix build .#name` on that system looks it up."""
    parts = name.split(".")
    if len(parts) == 3 and parts[0] in ("packages", "checks"):   # packages for Windows are built on Linux; a check runs where it is for
        return parts[2] in flake[parts[0]].get(parts[1], []) and (parts[0] == "packages" or parts[1] == system)
    return len(parts) == 1 and system is not None and name in flake["packages"].get(system, [])


# ── the form of what a release rests on ─────────────────────────────────────
# A fault can be written in more ways than anybody lists, and GitHub counts most of them as green. So what is allowed is written down
# here, and everything else is wrong. Whoever needs another form changes it in both places, and says why.

TOKENS = {name: {"required": True} for name in ("ATTIC_TOKEN_CI", "ATTIC_TOKEN_PUBLIC")}
RELEASE = "startsWith(github.ref, 'refs/heads/release/')"
# What only a release is asked. No push and no night would show that one of these is gone.
RELEASE_GATES = [
    {"name": "The core can move a state twice", "run": "grep -qx 'MOVES_AGAIN_UNRUN = True' tests/b1/launcher_end/launcher_renew.py"},
    {"name": "The catalogue's key is not the test key", "run": "bash nix/catalogue/release-key.sh nix/catalogue/key.pub"},
    {"name": "The release has its version", "run": 'test -s VERSION || { echo "::error::A release/** branch needs the file VERSION '
     'with the release\'s version, and it is missing or empty."; exit 1; }\n'}]   # the flake sees a tree without it as a development one
WINDOWS_GATE = {"name": "UTF-8 manifests, for a release", "if": RELEASE,
                "run": "nix build .#packages.x86_64-windows.ucrt-gate-release --no-link -L"}


def called(level):
    """The job of build.yml and of nightly.yml that calls checks.yml."""
    return {"permissions": {"contents": "read", "actions": "read"}, "uses": "./.github/workflows/checks.yml",
            "with": {"level": "${{ %s }}" % level}, "secrets": {name: "${{ secrets.%s }}" % name for name in TOKENS}}


def other_words(run):
    """What a step's script has besides one `nix build`, names of this flake and flags that change nothing about them."""
    script = commands(run).replace("${{ matrix.arch }}", "arch").strip()
    left = re.sub(r"^nix build(?=\s)|(?<=\s)(--no-link|-L|--keep-going|(--out-link|-o)\s+[\w-]+|\.#[\w.-]+)(?=\s|$)", "", script)
    return " ".join(left.split())


def misshapen(files):
    wrong = []

    def must(where, got, want, but=()):
        got = {key: value for key, value in got.items() if key not in but} if but else got
        if got != want:
            wrong.append(f"{where}: has to be {want}, and is {got}")

    build, nightly, checks = files["build.yml"]["jobs"], files["nightly.yml"]["jobs"], files["checks.yml"]["jobs"]
    for name in ("build.yml", "nightly.yml", "checks.yml"):
        must(name, files[name], {"permissions": {"contents": "read"}}, but=("name", True, "concurrency", "jobs"))   # True: YAML's `on`
    must("checks.yml, its secrets", files["checks.yml"][True]["workflow_call"].get("secrets"), TOKENS)
    must("build.yml, job checks", build.get("checks"), called(f"{RELEASE} && 'full' || 'push'"))
    must("nightly.yml, its jobs", nightly, {"checks": called("inputs.level || 'nightly'")})
    must("build.yml, its other jobs", list(build), ["checks", "release"])
    must("build.yml, job release", build.get("release", {}), {"needs": "checks", "if": f"github.event_name == 'push' && {RELEASE}"},
         but=("runs-on", "permissions", "steps"))
    must("build.yml, the commit of the release's tag", [step["with"].get("target_commitish") for step in build.get("release", {}).get("steps", [])
                                                        if "tag_name" in step.get("with", {})], ["${{ github.sha }}"])
    must("build.yml, the gates that only a release has", build.get("release", {}).get("steps", [])[1:1 + len(RELEASE_GATES)], RELEASE_GATES)
    must("checks.yml, job windows, the gate that only a release has",
         [step for step in checks.get("windows", {}).get("steps", []) if step.get("name") == WINDOWS_GATE["name"]], [WINDOWS_GATE])

    machine = ("runs-on", "timeout-minutes", "environment", "steps")
    must("checks.yml, job plan", checks.get("plan", {}), {"permissions": {"contents": "read", "actions": "read"},
                                                         "outputs": {job: "${{ steps.plan.outputs.%s }}" % job for job in JOBS}}, but=machine)
    must("checks.yml, job plan, step `plan`", [step for step in checks.get("plan", {}).get("steps", []) if step.get("id")],
         [{"name": "The jobs of this level", "id": "plan", "shell": "bash", "env": {"LEVEL": "${{ inputs.level }}"},
           "run": 'python3 ci/levels.py plan "$LEVEL" | tee -a "$GITHUB_OUTPUT"'}])
    must("checks.yml, job complete", checks.get("complete", {}),   # `night` goes by the name
         {"name": "complete (${{ inputs.level }})", "needs": ["plan", *JOBS], "if": "${{ always() }}"}, but=machine)
    must("checks.yml, job complete, its step", [step for step in checks.get("complete", {}).get("steps", []) if "uses" not in step],
         [{"name": "Every job of this level is green", "env": {"LEVEL": "${{ inputs.level }}", "RESULTS": "${{ toJSON(needs) }}"},
           "run": 'python3 ci/levels.py complete "$LEVEL" "$RESULTS"'}])
    for name, (_, steps) in STARTS.items():
        must(f"checks.yml, job {name}, what it runs", [step for step in checks.get(name, {}).get("steps", []) if "uses" not in step], steps)
    for name in JOBS:
        job, where = checks.get(name, {}), f"checks.yml, job {name}"
        its_own = name.startswith("windows")   # the repository names the machine
        must(where, job, {"needs": ["plan", STARTS[name][0]] if name in STARTS else "plan", "if": f"needs.plan.outputs.{name} != '[]'",
                          "strategy": {"fail-fast": False, "matrix": {"include": "${{ fromJSON(needs.plan.outputs.%s) }}" % name}},
                          **({} if its_own else {"runs-on": "${{ matrix.runner }}"})}, but=machine if its_own else machine[1:])
        for step in job.get("steps", []):
            at = f"{where}, step \"{step.get('name', '?')}\""
            if OURS.search(commands(step.get("run") or "")):
                must(at, step, {}, but=("name", "if", "run"))
                must(f"{at}, besides one `nix build` with names of this flake", other_words(step["run"]), "")
            else:   # what sets up, tests on the machine or packs
                must(at, {key: step[key] for key in ("continue-on-error", "shell") if key in step}, {})
    for name, text in files.items():
        for job in text["jobs"].values():
            for used in [job.get("uses")] + [step.get("uses") for step in job.get("steps") or []]:
                if used and not re.fullmatch(r"\./.*|[^@]+@[0-9a-f]{40}", used):
                    wrong.append(f"{name}: `{used}` can be another action tomorrow; take it by its commit")
    return wrong


def check(root, flake, waiting=WAITING):
    import yaml
    files = {path.name: yaml.safe_load(path.read_text()) for path in sorted((root / ".github/workflows").glob("*.y*ml"))}
    wrong, built, waited, jobs = misshapen(files), {}, set(), set()
    for file, text in files.items():
        starts = text.get("on", text.get(True))   # YAML reads a bare `on` as true
        by_hand = set(starts if isinstance(starts, (dict, list)) else [starts]) == {"workflow_dispatch"}
        for job_id, job in text["jobs"].items():
            if file == "checks.yml":
                jobs.add(job_id)
            for system, row in runs_on(file, job_id, job):
                for step in job.get("steps") or []:
                    # A step that runs only sometimes, or may fail, is no place for a check.
                    always = step.get("if") in (None, "${{ !cancelled() }}") and not step.get("continue-on-error")
                    for name, readable in names_in(step, row):
                        where = f"{file}, job {job_id}, step \"{step.get('name', '?')}\""
                        if not readable:
                            wrong.append(f"{where}: `{name}` cannot be read before it runs; write the names out")
                        elif in_flake(name, system, flake):
                            if file == "checks.yml" and always:
                                built.setdefault((system, name.split(".")[-1] if name.startswith("checks.") else name), set()).add(job_id)
                            if (file, name) in waiting:
                                wrong.append(f"{where}: `{name}` is there again; take it out of WAITING in ci/levels.py")
                        elif (file, name) in waiting and by_hand:
                            waited.add((file, name))
                        elif in_flake(name, (name.split(".") + [None])[1], flake):
                            wrong.append(f"{where}: `{name}` is for another system than its job's, {system}")
                        else:
                            wrong.append(f"{where}: the flake has no `{name}` on {system or 'a system that nobody can read here'}")
    for path in sorted((root / "ci").glob("*Jenkinsfile")):
        code = re.sub(r"(?m)^\s*//.*$", "", path.read_text())
        for name in re.findall(r"nix\.flake\(\s*['\"]([^'\"]+)['\"]", code):
            for system in [MAC] if path.name.startswith("macos") else [X86, ARM]:
                if not in_flake(name, system, flake):
                    wrong.append(f"{path.name}: the flake has no `{name}` on {system}")
    wrong += [f"{f}: `{n}` is waited for in ci/levels.py, and nothing names it" for f, n in waiting if (f, n) not in waited
              and not any(f"`{n}` " in w for w in wrong)]
    for job_id in sorted(jobs ^ (set(JOBS) | {"plan", "complete"})):
        wrong.append(f"job {job_id}: in checks.yml or in ci/levels.py, and not in both")
    for system in RUNNERS:
        for name in flake["checks"][system]:
            where = built.get((system, name), set())
            if len(where) != 1:
                wrong.append(f"check {name} on {system}: built by {' and '.join(sorted(where)) or 'no job'} of checks.yml; one job has to")
    waits = {job: made for job, (made, _) in STARTS.items() if job in JOBS}
    for job in [job for job, made in waits.items() if made not in JOBS]:
        wrong.append(f"job {job}: it starts what {waits.pop(job)} uploads, and ci/levels.py has no such job")
    for job, made in waits.items():
        for level in ("push", "nightly"):
            missing = [s for s in JOBS[job][level] if s not in JOBS[made][level]]
            if missing:
                wrong.append(f"job {made}: not at the level {level} on {missing}, where {job} waits for what it uploads")
    for job, by_level in JOBS.items():
        asked = {s for other, made in waits.items() if made == job for level in ("push", "nightly") for s in JOBS[other][level]}
        twice = [s for s in by_level["push"] if s in by_level["nightly"] and s not in asked]
        if twice:
            wrong.append(f"job {job}: {twice} in two levels, and no job asks for it")
    return list(dict.fromkeys(wrong)), built


def main(args):
    if len(args) == 2 and args[0] == "plan" and args[1] in LEVELS:
        print(plan(args[1]), end="")
        return 0
    if len(args) == 3 and args[0] == "complete" and args[1] in LEVELS:
        wrong = incomplete(args[1], json.loads(args[2]))
        print("\n".join(wrong) or f"every job of level {args[1]} is green")
        return bool(wrong)
    if len(args) == 2 and args[0] == "night":
        for fault in night(ask_github, args[1], datetime.datetime.now(datetime.timezone.utc)):
            print(f"::warning::{fault}")
        return 0
    if len(args) == 2 and args[0] == "check":
        wrong, built = check(pathlib.Path("."), json.loads(pathlib.Path(args[1]).read_text()))
        print("\n".join(wrong) or f"{len(built)} names in checks.yml, each in the flake; every check in one level")
        return bool(wrong)
    print(__doc__, file=sys.stderr)
    return 64


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
