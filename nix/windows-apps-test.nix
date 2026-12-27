# The folder that tests/windows/run-basecamp-win-apps.ps1 is run from: the steps, their catalogue for x86_64 Windows, and a
# Python to run them with, from this nixpkgs too. Its files are copied where they are linked: Windows has no use for links.
{ pkgs
, src
, catalog
, python ? pkgs.pkgsCross.ucrt64.python311
}:

pkgs.runCommand "logos-basecamp-apps-test-windows" { } ''
  mkdir -p $out/python/lib
  cp ${src}/tests/windows/run-basecamp-win-apps.ps1 ${src}/tests/b1/intents_e2e/intents_e2e.py $out/
  cp -r ${catalog} $out/catalog
  cp -rL ${python}/bin $out/python/bin
  cp -rL ${python}/lib/python3.11 $out/python/lib/python3.11
  chmod -R u+w $out/python
  test -f $out/python/bin/python3.11.exe
''
