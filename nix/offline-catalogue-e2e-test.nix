# [G1479] The settings' "Offline catalogue" on a session of the real package, by the window's own code (tests/catalogue_e2e): the
# test catalogue is added with the sheet, an app from it is installed and opened, and the catalogue is removed again. Before that,
# what is refused: a folder with nothing in it, another key under the same name, and a list that the Package Manager does not
# take after logosd has said ok.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnQtHost
, lcnViewKit
, lcnQtEmbed
, qtHostPkg
, shellModuleStatic
, storeDriver     # b1-store-driver: the window's own installing, without its sheet
, lcnPkg
, catalogue       # nix/catalogue
, appPkg
}:

let
  driver = common.stdenv.mkDerivation {
    pname = "catalogue-driver";
    version = common.version;
    inherit src;
    nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config ];
    buildInputs = [
      pkgs.qt6.qtbase
      pkgs.qt6.qtdeclarative
      pkgs.qt6.qtwayland
      pkgs.wayland
      pkgs.libxkbcommon
      pkgs.icu
      logosSdkCpp
      logosViewModule
      logosViewModuleRuntime
      basecampInstallerCommon
      lcnQtGuard
      lcnQtHost
      lcnViewKit
      lcnQtEmbed
      qtHostPkg
    ];
    dontUseCmakeConfigure = true;
    dontWrapQtApps = true;
    buildPhase = ''
      runHook preBuild
      cmake -S tests/catalogue_e2e -B build -GNinja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard};${lcnQtEmbed};${qtHostPkg}" \
        -DLCN_BASECAMP_SHELL_STATIC_DIR="${shellModuleStatic}" \
        -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
        -DLCN_VIEW_KIT_DIR="${lcnViewKit}" \
        -DLCN_QT_HOST_INCLUDE_DIR="${qtHostPkg}/include"
      cmake --build build
      runHook postBuild
    '';
    installPhase = ''
      mkdir -p "$out/bin"
      cp build/catalogue_driver "$out/bin/"
    '';
  };
in
pkgs.runCommand "logos-basecamp-offline-catalogue-e2e-test" {
  nativeBuildInputs = [ lcnPkg pkgs.b3sum pkgs.jq pkgs.procps pkgs.python3 ];
  passthru = { inherit driver; };
} ''
  set -euo pipefail
  WORK="$TMPDIR/oc"; BUNDLE="$WORK/app"; SESS="$WORK/sess"; USER_DIR="$WORK/user"
  mkdir -p "$USER_DIR" "$WORK/home"
  cp -a "${appPkg}" "$BUNDLE"
  chmod -R u+w "$BUNDLE"
  # Beside lcn-pkg, which it takes from nowhere else.
  cp ${driver}/bin/catalogue_driver "$BUNDLE/bin/"
  export HOME="$WORK/home" QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 LOGOS_NO_SCHEME_REGISTER=1
  export QML_IMPORT_PATH="" QML2_IMPORT_PATH=""
  LINK_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell_link.root")
  DECL_CBOR="$BUNDLE/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"
  ctl() { "$BUNDLE/bin/logosctl" --session-dir "$SESS" "$@"; }

  cleanup() {
    local rc=$?
    if [ "$rc" -ne 0 ]; then
      for f in "$WORK"/*.log "$SESS"/logs/*; do
        [ -f "$f" ] && { echo "=== $f ==="; grep -aEv 'get_readiness|host-stats|list_modules' "$f" | tail -n 80 || true; }
      done
    fi
    ctl daemon stop >/dev/null 2>&1 || true
    sleep 1
    pkill -f "$BUNDLE/" >/dev/null 2>&1 || true
  }
  trap cleanup EXIT
  fail() { echo "FAIL: $*"; exit 1; }

  # As a person starts it, without the development switch.
  start() {
    "$BUNDLE/bin/LogosBasecamp" --session-dir "$SESS" --user-dir "$USER_DIR" --node-mode managed --width 1280 --height 800 --timeout-ms 30000
  }
  # press COMMAND [FOLDER]: what the window says is in $said.
  press() {
    echo "-- $*"
    said=$(QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}" \
      timeout 400 "$BUNDLE/bin/catalogue_driver" "$SESS" "$@" 2> "$WORK/driver.log") || { echo "$said"; tail -30 "$WORK/driver.log"; fail "$*"; }
    sed 's/^/   /' <<< "$said"
  }
  says() { grep -qF -- "$1" <<< "$said" || fail "the window does not say: $1"; }
  # What adding a catalogue changes: logosd's settings, the trust file, the kept list and the store.
  facts() { (cd "$SESS" && sha256sum daemon-config.cbor trust.cbor state/modules/pm/catalog.kept && ls state/local-store); }
  open_app() {
    printf 'basecamp://app/%s' "$1" | ctl --json call basecamp_shell open_link --instance shell --contract "$LINK_ROOT" url=@- \
      | jq -e '.status == "ok" and .result.accepted' > /dev/null || fail "$1 does not open"
  }

  echo "== A new session offers nothing =="
  start
  press state
  says 'state: empty '
  first=$(facts)
  echo "$first"

  echo "== Refused, and nothing is changed =="
  mkdir "$WORK/nothing"
  press add "$WORK/nothing"
  says 'There is no offline catalogue in this folder'
  mkdir "$WORK/one"
  cp -r --no-preserve=mode ${catalogue.testStages}/openmetrics-ui/ ${catalogue.testStages}/COMMIT "$WORK/one/"
  (cd "$WORK" && lcn-pkg keygen --out:other.key > /dev/null)
  echo "$(cut -d' ' -f1 ${./catalogue/key.pub}) $(cut -c97-192 "$WORK/other.key")" > "$WORK/other.pub"
  bash ${./catalogue}/make-catalogue.sh --out "$WORK/foreign" --pub "$WORK/other.pub" --key "$WORK/other.key" "$WORK/one"
  press add "$WORK/foreign"
  says '"openmetrics-ui" is not signed with the key'
  cp -r --no-preserve=mode ${catalogue.testCatalogue} "$WORK/changed"
  object=$(ls -S "$WORK/changed/objects" | tail -n 2 | head -n 1)
  printf 'damaged!' | dd of="$WORK/changed/objects/$object" bs=1 seek=300 conv=notrunc status=none
  press add "$WORK/changed"
  says "The file objects/$object is damaged or was changed"
  press cancel ${catalogue.testCatalogue}
  says 'sheet: openmetrics-ui '
  says 'warning: for tests'
  says 'another session: Logos Basecamp is changing its list of apps'
  says 'state: empty '
  [ "$(facts)" = "$first" ] || { facts; fail "something was changed"; }
  test ! -e "$SESS/offline-catalogue/copy" || fail "the copy is still there"

  echo "== The Package Manager does not take the list after logosd has said ok: the old one is in use again =="
  press damaged ${catalogue.testCatalogue}
  says 'pin: logosd says ok'
  says 'The Package Manager does not use the list: package-unavailable: no catalog is in use. '
  says 'Your list of apps is as it was before. The publisher stays trusted for these apps.'
  # Meanwhile the page does not take "not read" for "nothing there".
  says 'refresh: package-unavailable: no catalog is in use. There is no list of apps yet, or it cannot be read.'
  press state
  says 'state: empty '
  if grep -q '^offered: nothing' <<< "$said"; then fail "no list is in use"; fi

  echo "== It takes the list when the window is already going back: the old one is refused by its number, and the new one stays =="
  press late ${catalogue.testCatalogue}
  says 'pin: the Package Manager has taken the new list'
  [ "$(grep -c '^pin: logosd says ok' <<< "$said")" -eq 3 ] || fail "not the new list, the old one and the new one again"
  if grep -q '^refused: ' <<< "$said"; then fail "the list is there, and the window says no"; fi
  press state
  says 'state: inUse '
  [ "$(sed -n 's/^offered: //p' <<< "$said" | tr ',' '\n' | wc -l)" -eq 6 ] || fail "the Package Manager does not offer the six apps"
  press remove
  says 'state: empty '

  echo "== The test catalogue =="
  press add ${catalogue.testCatalogue}
  [ "$(grep -c '^sheet: ' <<< "$said")" -eq 6 ] || fail "the sheet does not name the six apps"
  says 'said: The catalogue was added.'
  says 'state: inUse '
  [ "$(sed -n 's/^offered: //p' <<< "$said" | tr ',' '\n' | wc -l)" -eq 6 ] || fail "the Package Manager does not offer the six apps"
  version=$(sed -n 's/^offered: //p' <<< "$said" | tr ',' '\n' | sed -n 's/^openmetrics-ui //p')
  press add ${catalogue.testCatalogue}
  says 'said: This catalogue was added already. Nothing has changed.'
  if grep -q '^sheet: ' <<< "$said"; then fail "a sheet, and nothing to add"; fi

  echo "== The files of the apps are gone: the window says so, and adding the catalogue again brings them back =="
  for object in $(ls ${catalogue.testCatalogue}/objects); do rm -f "$SESS/state/local-store/$object"; done
  press show openmetrics-ui "$version"
  says 'refused: package-unavailable: "openmetrics-ui@'
  says "The app's file cannot be read. "
  press add ${catalogue.testCatalogue}
  says 'said: The catalogue was added.'
  press show openmetrics-ui "$version"
  says 'shown: openmetrics-ui '

  echo "== An app from it: installed, and opened =="
  ${storeDriver}/bin/b1_store_driver install-expect-ok "$SESS" "$DECL_CBOR" openmetrics-ui "$version" catalogue-1 | tee "$WORK/installed"
  back=$(sed -nE 's/.*openmetrics_ui_backend=([^ ]+).*/\1/p' "$WORK/installed")
  view=$(sed -nE 's/.*openmetrics_ui_view=([^ ]+).*/\1/p' "$WORK/installed")
  open_app openmetrics_ui
  ctl --timeout 60s module wait openmetrics_ui_view --instance "$view" --state ready

  echo "== The catalogue is there after a restart, and the app too =="
  ctl daemon stop
  sleep 2
  start
  press state
  says 'state: inUse '
  open_app openmetrics_ui
  ctl --timeout 60s module wait openmetrics_ui_view --instance "$view" --state ready

  echo "== Removed: the app stays, after a restart too =="
  press remove
  says 'state: empty '
  says "The apps that you installed are still there"
  [ "$(grep '^offered: ' <<< "$said")" = 'offered: ' ] || fail "something is still offered"
  ctl --timeout 30s module wait openmetrics_ui_view --instance "$view" --state ready
  command=$(sed -n 's/^said: .*terminal: logosctl //p' <<< "$said")
  test -n "$command" || fail "no command"
  ctl daemon stop
  sleep 2
  start
  open_app openmetrics_ui
  ctl --timeout 60s module wait openmetrics_ui_view --instance "$view" --state ready

  echo "== The command that the page names takes the key out, and with it the app. The button brings both back =="
  ctl daemon stop
  sleep 2
  eval "\"$BUNDLE/bin/logosctl\" $command"
  start
  # The window's words say so too.
  if ctl --timeout 60s module start openmetrics_ui_backend --instance "$back" > "$WORK/no-key" 2>&1; then
    cat "$WORK/no-key"; fail "an app starts, and its publisher's key is gone"
  fi
  grep -v NON-PRODUCTION "$WORK/no-key"
  press add ${catalogue.testCatalogue}
  says 'sheet: openmetrics-ui '
  says 'state: inUse '
  open_app openmetrics_ui
  ctl --timeout 60s module wait openmetrics_ui_view --instance "$view" --state ready

  if grep -a 'ended unexpectedly' "$SESS/logs/logosd.log"; then fail "a Module Host crashed"; fi
  trap - EXIT
  cleanup
  mkdir -p "$out"
  echo "offline catalogue: passed" > "$out/result.txt"
''
