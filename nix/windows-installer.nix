# NSIS installer for a bundled Windows Basecamp tree.
#
# `pkgs` is the BUILD system's, never the target's. makensis, objdump and the
# icon conversion RUN on the builder, so reaching for packages.x86_64-windows
# here would put a PE where a native binary has to execute -- the same rule lgx
# and nix-bundle-dir already follow.
#
# Deliberately kept in this repo rather than started as a sibling of
# nix-bundle-appimage / nix-bundle-macos-app: Basecamp is the only consumer
# today. It is written as a plain function over `bundle` so that lifting it into
# a nix-bundle-nsis flake later is a move rather than a rewrite.
{ pkgs
, bundle
, version
, name ? "Logos Basecamp"
, exeName ? "LogosBasecamp.exe"
, publisher ? "Logos"
, icon
  # install-folder.exe, which the setup program asks about the folder that the person chose [G1480].
, folderHelper
  # Checks of the bundle that have to pass before there is an installer.
, gate ? [ ]
}:

let
  # A Windows file name has no room for the space in `name`, and this is the
  # string a user downloads and later searches for.
  slug = "logos-basecamp";
in
pkgs.runCommand "${slug}-installer-${version}"
  {
    nativeBuildInputs = [ pkgs.nsis pkgs.imagemagick pkgs.binutils pkgs.b3sum ];
    inherit gate;
    meta.description = "Windows installer for ${name} ${version}";
  }
  ''
    set -eo pipefail
    mkdir -p "$out"

    # -L DEREFERENCES, and that is the whole ballgame. A third of the bundle's
    # bin/ reaches its DLLs through symlinks into /nix/store; an installer built
    # over those links ships a tree that dies with 0xC0000135 before main(),
    # with no output at all. It is the same failure nix-bundle-lgx once shipped
    # by letting `cp -a` imply --no-dereference.
    stage="$PWD/stage"
    mkdir -p "$stage"
    cp -rL --no-preserve=mode,ownership ${bundle}/. "$stage/"

    staged=$(find "$stage" -type f | wc -l | tr -d ' ')
    echo "staging $staged file(s) from ${bundle}"
    [ "$staged" -gt 0 ] || { echo "the bundle staged empty"; exit 1; }

    # Assert the dereference DIRECTLY rather than inferring it from a file
    # count. A staging that quietly kept links is invisible in an exit code,
    # and this is the only check standing between that and a shipped installer.
    links=$(find "$stage" -type l | wc -l | tr -d ' ')
    [ "$links" -eq 0 ] || {
      echo "$links symlink(s) survived staging; the installed tree would carry"
      echo "dangling links into /nix/store and die 0xC0000135 before main()"
      find "$stage" -type l | head -5
      exit 1
    }
    [ -f "$stage/bin/${exeName}" ] || {
      echo "no bin/${exeName} staged; the installer would have nothing to launch"
      exit 1
    }

    # The installer's whole user-visible promise is a GUI that opens with no
    # console behind it, and a CUI image breaks that silently. Assert it on BOTH
    # LogosBasecamp.exe and lcn-qt-host.exe (Form B host group "ui", NC-P6-12)
    # where the artifact is made rather than trusting a CMake property survived.
    # Fails closed: a reader that cannot parse the PE yields an empty string,
    # which is not 00000002 either.
    for gui_exe in "${exeName}" "lcn-qt-host.exe"; do
      [ -f "$stage/bin/$gui_exe" ] || {
        echo "missing required GUI executable bin/$gui_exe in staged bundle"
        exit 1
      }
      subsystem=$(objdump -p "$stage/bin/$gui_exe" 2>/dev/null \
                    | sed -n 's/^Subsystem[[:space:]]*\([0-9]*\).*/\1/p' | head -1)
      if [ "$subsystem" != "00000002" ]; then
        echo "$gui_exe reports PE subsystem '$subsystem', expected 00000002 (Windows GUI)."
        echo "A console-subsystem image is handed a console window by the OS before"
        echo "main() runs. Set WIN32_EXECUTABLE on the target."
        exit 1
      fi
    done

    # [P6-C2] Assert trusted-native.list + embedder-module beside bin/lcn-qt-host.exe match
    # the live BLAKE3-256 digest of the shipped libbasecamp_shell.dll!
    [ -f "$stage/bin/trusted-native.list" ] || { echo "missing bin/trusted-native.list"; exit 1; }
    [ -f "$stage/bin/embedder-module" ] || { echo "missing bin/embedder-module"; exit 1; }
    [ "$(tr -d ' \t\r\n' < "$stage/bin/embedder-module")" = "basecamp_shell" ] || {
      echo "bin/embedder-module does not name basecamp_shell"
      exit 1
    }
    shell_dll="$stage/lib/logos-core/libbasecamp_shell.dll"
    [ -f "$shell_dll" ] || { echo "missing lib/logos-core/libbasecamp_shell.dll"; exit 1; }
    actual_b3=$(b3sum --no-names "$shell_dll")
    grep -qx "basecamp_shell $actual_b3" "$stage/bin/trusted-native.list" || {
      echo "bin/trusted-native.list digest mismatch against $shell_dll ($actual_b3)"
      exit 1
    }

    # It runs from the setup program's temporary folder, where none of the bundle's libraries is.
    beside=$(objdump -p ${folderHelper} | sed -n 's/^[[:space:]]*DLL Name: //p' | grep -Eiv '^(api-ms-win-.*|ucrtbase|kernel32|advapi32|shell32|user32|version|ws2_32|ntdll)(\.dll)?$' || true)
    [ -z "$beside" ] || { echo "install-folder.exe needs libraries that are not Windows' own: $beside"; exit 1; }

    # It is not in the bundle, whose gate looks for this in the other programs [G1483].
    strings -el ${folderHelper} | grep -A1 -x FileDescription | grep -x "Logos Basecamp" > /dev/null \
      || { echo "install-folder.exe has not the description \"Logos Basecamp\" (launcher/BasecampProgram.rc.in)"; exit 1; }

    magick ${icon} -define icon:auto-resize=256,128,64,48,32,16 "$PWD/app.ico"

    # VIProductVersion takes exactly four numeric fields, so a tag like
    # 0.0.0-dev has to be reduced rather than passed through.
    quad=$(printf '%s' "${version}" | sed 's/[^0-9.].*$//' \
             | awk -F. '{printf "%d.%d.%d.%d", $1+0, $2+0, $3+0, $4+0}')

    out_exe="$out/${slug}-${version}-x86_64-setup.exe"
    makensis -V3 \
      -DAPPNAME="${name}" \
      -DAPPVERSION="${version}" \
      -DAPPVERSION_QUAD="$quad" \
      -DAPPPUBLISHER="${publisher}" \
      -DAPPEXE="${exeName}" \
      -DAPPICON="$PWD/app.ico" \
      -DSTAGEDIR="$stage" \
      -DFOLDERHELPER="${folderHelper}" \
      -DOUTFILE="$out_exe" \
      ${./nsis/logos-basecamp.nsi}

    [ -f "$out_exe" ] || { echo "makensis produced no installer"; exit 1; }
    size=$(stat -c %s "$out_exe")
    echo "installer: $(( size / 1024 / 1024 )) MB from $staged staged file(s)"
    # Solid LZMA over this tree lands near 65 MB. Under 16 means File /r matched
    # a fraction of it, which makensis reports as success -- a wildcard that
    # matches SOMETHING is not an error.
    [ "$size" -gt $((16 * 1024 * 1024)) ] || {
      echo "installer is only $(( size / 1024 / 1024 )) MB; the payload is short"
      exit 1
    }
  ''
