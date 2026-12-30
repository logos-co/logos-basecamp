#!/usr/bin/env python3
"""macos-signed.py <LogosBasecamp.app/Contents> <sign-and-notarize.sh>: the script signs each program and library of the app.

The build signs the app for this Mac only. A release is signed again by that script, from lists of its own, and Apple refuses an app with one
file that is not. Nothing else sees such a file before a release does.
"""
import os
import re
import sys

NOT_SIGNED = [
    # A built-in app's view library: core loads it by its digest, which a signature would change. Open until the first signed release.
    "Resources/share/logos-basecamp/builtins/app_manager_ui/libapp_manager_ui_view.view.dylib",
    "Resources/share/logos-basecamp/builtins/package_manager_ui/libpackage_manager_ui_view.view.dylib",
]


def machine_code(contents):
    for folder, _, files in os.walk(contents):
        for path in (os.path.join(folder, name) for name in files):
            if not os.path.islink(path):
                with open(path, "rb") as file:
                    if file.read(4) in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"):
                        yield os.path.relpath(path, contents)


def main(contents, script):
    with open(script, encoding="utf-8") as file:
        text = file.read()
    programs = re.findall(r'^ +"\$\{CONTENTS\}/(\S+)"(?: \\|; do)$', text.partition("for exe in")[2].partition("; do\n")[0] + "; do", re.M)
    libraries = re.search(r"""find \\\n((?: +"\$\{CONTENTS\}/\S+" \\\n)+) +-name '\*\.dylib' -type f""", text)
    folders = re.findall(r"\$\{CONTENTS\}/(\S+)\"", libraries.group(1)) if libraries else []
    if not programs or not folders or "-name '*.framework' -type d" not in text:
        sys.exit("macos-signed: sign-and-notarize.sh no longer names what it signs in the way that this check reads")

    def signed(path):
        framework = re.fullmatch(r"Frameworks/([^/]+)\.framework/Versions/A/\1", path)
        return path in programs or framework or path.endswith(".dylib") and any(path.startswith(folder + "/") for folder in folders)

    found = sorted(machine_code(contents))
    left = [path for path in found if not signed(path)]
    wrong = [f"{path}: sign-and-notarize.sh does not sign it" for path in left if path not in NOT_SIGNED]
    wrong += [f"{e}: the app has no such file" for e in NOT_SIGNED if e not in left]
    if not found:
        wrong.append("the app holds no program")
    print(*(f"macos-signed: {line}" for line in wrong or [f"{len(found) - len(left)} programs and libraries, {len(left)} left out by name"]), sep="\n")
    return int(bool(wrong))


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
