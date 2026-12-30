# What the apps ask through intents_module, end to end: the shell in lcn-qt-host with its window on an X
# server, a person's answers from that server's keyboard, both managers, an app as its repository builds
# it, and an app of the test's own that asks for what it may not. The steps are in
# tests/b1/intents_e2e/intents_e2e.py. With Form B's package the same steps also show that the install lets
# the app into the window and that it opens in the running one, and the notice for an app that the window
# cannot take, its "Not now" and its "Restart window".
{ pkgs
, catalog
, appPkg
, name ? "intents-e2e-test"
}:

pkgs.runCommand "logos-basecamp-${name}" {
  nativeBuildInputs = [ pkgs.openbox pkgs.procps pkgs.python3 pkgs.stalonetray pkgs.xdotool pkgs.xorg.xmessage pkgs.xorg.xorgserver pkgs.xorg.xprop pkgs.xorg.xwd ];
  passthru = { inherit catalog; };
} ''
  set -o pipefail
  python3 -I ${../tests/b1/intents_e2e/intents_e2e.py} ${appPkg} ${catalog} "$TMPDIR/e2e" | tee "$out"
''
