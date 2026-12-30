#!/usr/bin/env python3
"""The levels of CI, and whether the workflows still fit the flake.

usage: levels.py plan <level>                 the jobs of a level, as lines for $GITHUB_OUTPUT
       levels.py complete <level> <results>   fails unless every job of the level is green (results: toJSON(needs))
       levels.py check <names.json>           fails when a workflow names something that the flake has not, or a check runs in no
                                              level or in two (nix/ci-workflows.nix, the flake's check `ci-workflows`)

Levels: `push` (a push to master, a pull request), `nightly` (what push leaves out, every night), `full` (both: a release).
"""
import itertools
import json
import pathlib
import re
import sys

X86, ARM, MAC = "x86_64-linux", "aarch64-linux", "aarch64-darwin"
RUNNERS = {X86: "ubuntu-latest", ARM: "ubuntu-24.04-arm", MAC: "macos-latest"}
FLOOR = {X86: "ubuntu-26.04", ARM: "ubuntu-26.04-arm"}   # the Linux floor itself [G1202]

# Every job of checks.yml but `plan` and `complete`: at which level it runs on which system. A job has each system once.
JOBS = {
    "linux":        {"push": [X86], "nightly": [ARM]},   # with one test of the whole program in Form B, the form of macOS and Windows
    "linux-long":   {"push": [], "nightly": [X86, ARM]},
    "appimage":     {"push": [X86], "nightly": [ARM]},
    "linux-floor":  {"push": [X86], "nightly": [ARM]},
    "macos":        {"push": [MAC], "nightly": []},
    "macos-long":   {"push": [], "nightly": [MAC]},
    "macos-app":    {"push": [MAC], "nightly": []},
    "windows":      {"push": [X86], "nightly": []},   # cross-built on Linux
    "windows-long": {"push": [], "nightly": [X86]},
}
LEVELS = {"push": ["push"], "nightly": ["nightly"], "full": ["push", "nightly"]}

# Names that a workflow waits for, with the reason. Such a workflow may be started by hand only.
WAITING = {
    ("doctests.yml", "bin-bundle-dir-inspector"): "the doc-tests' bundle, gone with the port (docs/decisions.md, G1202)",
}


def systems(job, level):
    return [s for part in LEVELS[level] for s in JOBS[job][part]]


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
    if len(parts) == 3 and parts[0] in ("packages", "checks"):
        return parts[2] in flake[parts[0]].get(parts[1], [])
    return len(parts) == 1 and system is not None and name in flake["packages"].get(system, [])


def check(root, flake, waiting=WAITING):
    import yaml
    wrong, built, waited, jobs = [], {}, set(), set()
    for path in sorted((root / ".github/workflows").glob("*.y*ml")):
        text = yaml.safe_load(path.read_text())
        starts = text.get("on", text.get(True))   # YAML reads a bare `on` as true
        by_hand = set(starts if isinstance(starts, (dict, list)) else [starts]) == {"workflow_dispatch"}
        for job_id, job in text["jobs"].items():
            if path.name == "checks.yml":
                jobs.add(job_id)
            for system, row in runs_on(path.name, job_id, job):
                for step in job.get("steps") or []:
                    # A step that runs only sometimes, or may fail, is no place for a check.
                    always = step.get("if") in (None, "${{ !cancelled() }}") and not step.get("continue-on-error")
                    for name, readable in names_in(step, row):
                        where = f"{path.name}, job {job_id}, step \"{step.get('name', '?')}\""
                        if not readable:
                            wrong.append(f"{where}: `{name}` cannot be read before it runs; write the names out")
                        elif in_flake(name, system, flake):
                            if path.name == "checks.yml" and always:
                                built.setdefault((system, name.split(".")[-1] if name.startswith("checks.") else name), set()).add(job_id)
                            if (path.name, name) in waiting:
                                wrong.append(f"{where}: `{name}` is there again; take it out of WAITING in ci/levels.py")
                        elif (path.name, name) in waiting and by_hand:
                            waited.add((path.name, name))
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
    for job, by_level in JOBS.items():
        twice = [s for s in by_level["push"] if s in by_level["nightly"]]
        if twice:
            wrong.append(f"job {job}: {twice} in two levels")
    return list(dict.fromkeys(wrong)), built


def main(args):
    if len(args) == 2 and args[0] == "plan" and args[1] in LEVELS:
        print(plan(args[1]), end="")
        return 0
    if len(args) == 3 and args[0] == "complete" and args[1] in LEVELS:
        wrong = incomplete(args[1], json.loads(args[2]))
        print("\n".join(wrong) or f"every job of level {args[1]} is green")
        return bool(wrong)
    if len(args) == 2 and args[0] == "check":
        wrong, built = check(pathlib.Path("."), json.loads(pathlib.Path(args[1]).read_text()))
        print("\n".join(wrong) or f"{len(built)} names in checks.yml, each in the flake; every check in one level")
        return bool(wrong)
    print(__doc__, file=sys.stderr)
    return 64


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
