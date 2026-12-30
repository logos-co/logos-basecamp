#!/usr/bin/env python3
"""Whether packages of Basecamp name the commit and the version that they are of [G1481]. Run by nix/package-gates.nix.

Each package is a folder with the app, an AppImage or a Windows setup program in one. The launcher has the version, and the shell
the commit and the version. No file may have what the checks' builds have in their place."""

import argparse
import os
import struct
import subprocess
import sys
import tempfile

LAUNCHERS = ("LogosBasecamp", "LogosBasecamp.bin", "LogosBasecamp.exe")
SHELLS = ("libbasecamp_shell.so", "libbasecamp_shell.dylib", "libbasecamp_shell.dll")


def unpacked(package, work):
    """The folder with the package's files."""
    files = os.listdir(package)
    if len(files) != 1 or not files[0].endswith((".AppImage", "-setup.exe")):
        return package
    packed, to = os.path.join(package, files[0]), tempfile.mkdtemp(dir=work)
    if packed.endswith(".AppImage"):
        with open(packed, "rb") as f:   # the file system comes after the program: a 64-bit ELF ends with its section headers
            head = f.read(64)
        end = struct.unpack_from("<Q", head, 40)[0] + struct.unpack_from("<H", head, 58)[0] * struct.unpack_from("<H", head, 60)[0]
        command = ["unsquashfs", "-q", "-n", "-f", "-o", str(end), "-d", to, packed]
    else:
        command = ["7z", "x", "-y", "-bd", "-bso0", "-o" + to, packed]
    subprocess.run(command, check=True)
    return to


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--commit", required=True)
    args.add_argument("--version", required=True, help="empty for a tree that is no commit")
    args.add_argument("--no-commit", required=True)
    args.add_argument("package", nargs="+")
    args = args.parse_args()
    said = '{"commit":"%s","name":"logos-basecamp"}'
    commit, version = (said % args.commit).encode(), args.version.encode()
    checks = "pre-release-" + args.no_commit[:7]
    refused = [(said % args.no_commit).encode(), checks.encode(), checks.encode("utf-16-le")]
    wrong = []
    for package in args.package:
        with tempfile.TemporaryDirectory() as work:
            launchers = shells = 0
            for folder, _, names in os.walk(unpacked(package, work)):
                for name in names:
                    path = os.path.join(folder, name)
                    if os.path.islink(path):
                        continue
                    with open(path, "rb") as f:
                        b = f.read()
                    where = f"{os.path.basename(package)}: {name}"
                    if any(r in b for r in refused):
                        wrong.append(f"{where} is of a build for the checks: it names no commit")
                    if name in LAUNCHERS and b[:2] != b"#!":
                        launchers += 1
                        if version not in b:
                            wrong.append(f"{where} does not name the version {args.version}")
                    if name in SHELLS:
                        shells += 1
                        if commit not in b or args.version.encode("utf-16-le") not in b:
                            wrong.append(f"{where} does not name the commit {args.commit} and the version {args.version}")
            if (launchers, shells) != (1, 1):
                wrong.append(f"{os.path.basename(package)} has {launchers} launchers and {shells} shells, and not one of each")
        print(f"{package}: looked at")
    if wrong:
        sys.exit("\n".join(wrong))
    print(f"each names the commit {args.commit} and the version {args.version or '(none)'}")


if __name__ == "__main__":
    main()
