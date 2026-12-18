# Decisions

This repository's rows of the decisions ledger. Planning copies them into logos-core-nim's
`docs/DECISIONS.md`, as for every repository. Labels:
- `[SPEC X l.n]`: the spec mandates the choice (logos-lips `6cac8335`, cited by line);
- `[Gn]`: a recorded decision;
- `IMPL`: this repository's default.

### G1202: The Linux floor, Ubuntu 26.04 first, by one version record in two files
- **Kind:** decision (the owner, 2026-12-17: "let's do, as an intermediate step, raise the minimum ubuntu
  version to 26.04. We'll drop it to 24.04 later") · **Specs:** none.
- **Why there is a floor:** Basecamp's process is built on logos-qt-host's nixpkgs, release-26.11 (its G1142,
  G1158), for Qt 6.12.1. The AppImage carries its libraries but takes glibc, libstdc++, libgcc_s, the GL
  drivers and a few more from the host, so the oldest Linux it runs on is the one whose glibc has every version
  the bundle asks for.
- **Decision:**
  - The Linux floor is **Ubuntu 26.04** (glibc 2.43), on x86-64 and aarch64. 24.04 is a later step, planned
    apart.
  - 26.11's glibc (2.44) gives a new version, `GLIBC_2.44`, to `cosh` and `sinh` and to nothing else, and keeps
    the older ones beside them (`GLIBC_2.2.5` on x86-64, `GLIBC_2.17` on aarch64), which are the only ones
    26.04's libm has. In the bundle, exactly two files ask for them at 2.44: `libQt6Qml.so.6.12.1` and
    `libsqlite3.so.3.54.1`.
  - Every Linux bundle goes through `nix/glibc-repoint.nix` (in `dirBundler`): in each file that asks libm for
    `cosh` and `sinh` at `GLIBC_2.44` and for nothing else at that version, the one version record is made to
    name the older version (its hash and its name offset; 5 bytes on x86-64). Nothing is rebuilt, so what ships
    is what Nix's tests ran, apart from that record. The step refuses any other file at `GLIBC_2.44`, and fails
    unless the files it changes are exactly the two on its written list and unless hostPkgs' libm defines both
    functions at the older version.
  - `glibc-gate` holds every ELF file of `bin-bundle-dir` to what the floor's own libraries define, as
    released: `GLIBC_2.*` ≤ 2.43, `GLIBCXX` ≤ 3.4.35, `CXXABI` ≤ 1.3.17, `GCC` ≤ 14.0.0 (16.0 on aarch64),
    only the `GLIBC_ABI_*` markers that libc has, no `GLIBC_PRIVATE`, and no version needs that only the
    dynamic section shows. `glibc-gate-negative` checks that it refuses each of its controls for its own reason.
  - `glibc-repoint-test` runs the step on 26.11's own `libsqlite3` and `libQt6Qml`, loads the changed files
    with the real loader (the bindings at the older version; a wrong hash refused), and on toy libraries
    against a stand-in libm for each refusal.
  - **The host's libraries are a written list,** `nix/host-libraries.txt` (Q1's leftovers plan §1, Fable's
    review of it): each name the bundle needs from the host, with its 26.04 package (and an architecture for the
    loader's), and the packages it opens or reads only at run time, which the clean VM's maps proved.
    `host-sonames-gate` holds `bin-bundle-dir` to the list both ways: a name some file needs (`DT_NEEDED`, or a
    program's interpreter) that the bundle carries nowhere the loader looks (`lib/`, or a folder the file's own
    `$ORIGIN` run path names) must be on the list, and every name on it must be needed. Only a file whose real
    path is in the bundle carries or holds a name. A library held where the loader does not look, a run path
    that leaves the bundle, a link that leaves it and an interpreter that is not the architecture's loader are
    findings too. `host-sonames-gate-negative` has seven controls, the last three on files made with patchelf. CI's `linux-floor` installs the list's packages, and
    `linux-floor-check.sh` (check 6) finds each name on the runner with `ldconfig` and its package with
    `dpkg -S`. The README's list of host libraries names exactly the list's packages.
  - CI's `linux-floor` job starts the AppImage it builds on GitHub's Ubuntu 26.04 runners, x86-64 and arm64
    (`scripts/linux-floor-check.sh`), and `release` waits for it. Once `build-appimage` is repaired, the job is
    to test the AppImage that job uploads, which `release` publishes.
  - `doctests.yml`'s run job is set to `ubuntu-26.04` too, for when its bundle is back: `bin-bundle-dir-inspector`
    has not been in the flake since 9f7b6dc4. When it returns, it must go through `dirBundler`, or it asks for
    2.44.
- **Measured** (q1 item 5 plan draft 4, Fable's reviews of drafts 3 and 4): a clean Ubuntu 26.04 with only its
  released packages, and a 26.04.1 desktop host with its updates, both x86-64: the changed AppImage starts
  offscreen, under X and, as the file itself, under Wayland with one app's view open in its sandbox; the
  unchanged one is refused at load on `GLIBC_2.44` from exactly those two files. Ubuntu 26.04's arm64
  libraries were read from its packages: libm has `cosh` and `sinh` at `GLIBC_2.17` only.
- **Limits:**
  - What Qt and Mesa open by name at run time (`dlopen`: `libGL.so.1`, Mesa's drivers) and fontconfig's files
    are on the list as run-time packages from the VM's maps; no `DT_NEEDED` shows them, so the gate cannot.
  - The list's aarch64 lines are the x86-64 names with aarch64's loader: CI's first arm64 run proves them.
  - App packages (LGX) are not bundled here. An app library built on 26.11 that calls `cosh` or `sinh` would
    ask for 2.44 too; the package builder (on 25.11 today) is to refuse an app library that needs more than
    Basecamp's floor before it moves.
  - Libraries without symbol versions (harfbuzz, fontconfig) are outside the gate; only the start on the floor
    sees a function missing from them.
- **Status:** built. The README's line waits for the first green `linux-floor` run on both runners.
