#!/usr/bin/env python3
"""Whether derivations are built from Basecamp's whole repository, or name its commit [G1481]. Run by nix/app-inputs.nix."""

import argparse
import ast
import os
import re
import sys

# As flake.nix writes them (buildInfoOf): the list of commits in the app, and the version. A derivation may have them as JSON in JSON.
NAMED = re.compile(r'"commit":"([^"]*)","name":"logos-basecamp"|\bpre-release-([0-9a-f]{7})\b')


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--source", action="append", default=[], help="Basecamp's own: each has to be among the inputs")
    args.add_argument("--release", action="store_true", help="they may name a commit")
    args.add_argument("derivation", nargs="+")
    args = args.parse_args()
    wrong, sources, asked, seen = [], set(), list(args.derivation), set()
    while asked:
        path = asked.pop()
        if path in seen:
            continue
        seen.add(path)
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            text = f.read()
        _, drvs, srcs, _, _, arguments, env = ast.literal_eval(text.removeprefix("Derive"))
        asked += [d[0] for d in drvs]
        for src in set(srcs) - sources:
            sources.add(src)
            if os.path.exists(src + "/flake.nix") and os.path.exists(src + "/nix/sources.nix"):
                wrong.append(f"{path} is built from the whole repository, {src}")
        for said in [] if args.release else [*arguments, *(value for _, value in env)]:
            wrong += [f"{path} names a commit of Basecamp, {c}" for c in map("".join, NAMED.findall(said.replace("\\", ""))) if c.strip("0")]
    wrong += [f"{s} is no input: something else is built in its place" for s in args.source if s not in sources]
    wrong += [f"{s} has {folder}/, and a change there would build the app again"
              for s in args.source for folder in ("tests", "docs", "ci", ".github") if os.path.exists(f"{s}/{folder}")]
    if wrong:
        sys.exit("\n".join(sorted(wrong)))
    print(f"{len(seen)} derivations and {len(sources)} sources: only Basecamp's own ones" + ("" if args.release else ", and no commit"))


if __name__ == "__main__":
    main()
