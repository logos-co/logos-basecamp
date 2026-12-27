# A real view package of format 1, staged as `lcn-view-kit` and `lcn-pkg` do it, and the declaration of a view's configuration:
# what tst_view_verifier looks at. `platform`: whose view stub it has, as `lcn-view-kit stage` names it. Without it, of the system
# that builds it.
{ pkgs, lcnViewKit, lcnPkg, platform ? null }:

pkgs.runCommand "b1-q5-test-view-fixture" {
  nativeBuildInputs = [ lcnViewKit lcnPkg ];
} ''
  set -euo pipefail
  mkdir -p "$TMPDIR/qml" "$out/stage"
  cat > "$TMPDIR/qml/Main.qml" <<'EOF'
import QtQuick
import QtQuick.Layouts

Rectangle {
    width: 320
    height: 200
    color: "#2244aa"
    Text {
        anchors.centerIn: parent
        text: "B1 Probe View"
        color: "#ffffff"
    }
}
EOF
  lcn-view-kit config-decl \
    --schema "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
    --out "$out/qt_view_config.decl.cbor"

  lcn-view-kit stage \
    --package b1_probe_app \
    --version 1.0.0 \
    --module b1_probe_view \
    --qml-dir "$TMPDIR/qml" \
    --entry Main.qml \
    --title "B1 Probe View" \
    --stub-format 1 \
    ${pkgs.lib.optionalString (platform != null) "--platform ${platform}"} \
    --schema-cddl "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
    --out "$out/stage"

  lcn-pkg manifest build "$out/stage/manifest.edn" \
    --variants:"$out/stage/variants" \
    --out:"$out/stage/manifest.cbor"
''
