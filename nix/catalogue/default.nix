# The offline catalogue [G1479]: the apps that Basecamp comes without, as a folder that a person adds. Three steps:
#   - `stages`: the unsigned stage of each app for one system, checked with the tools of this Basecamp, and the number of the
#     `commit` that they are of. No test here is built from that number, or each commit would run all of them again;
#   - `make`: joins the stages of all systems, signs and writes the folder (make-catalogue.sh);
#   - `testCatalogue`: the folder for this system alone, signed with the test key.
# `test.key` is the private half of the test key, for everybody to read. `key.pub` is the key that Basecamp is built with:
# the test key until the publisher's own takes its place, and release-key.sh holds every release to that.
#
# `apps`: the `app-lgx` outputs. Each holds its unsigned stage as `staged/`, beside a `.lgx` that a key signed which was thrown
# away; nothing here reads that one.
{ pkgs, lcnPkg, lcnQtHost, lcnViewKit, stubPlatform, apps, commit }:

let
  one = builtins.head apps;
  tools = [ lcnPkg pkgs.b3sum pkgs.coreutils pkgs.gnused pkgs.jq ];

  apart = pkgs.runCommand "basecamp-catalogue-apps" { nativeBuildInputs = tools ++ [ lcnQtHost lcnViewKit ]; } ''
    set -euo pipefail
    mkdir -p "$out"
    for app in ${toString apps}; do
      lcn-pkg merge-stages --stage:"$app/staged" --out:stage --json > stage.json
      dir="$out/$(jq -r .package stage.json)"
      test ! -e "$dir"
      mv stage "$dir"

      # The view's stub is the one that Basecamp makes for the name itself, and its QML passes Basecamp's check.
      stub=$(find "$dir/variants" -type f -name 'lib*.view.*')
      view=$(basename "$stub" | sed 's/^lib//; s/\.view\..*$//')
      [ "$(b3sum --no-names "$stub")" = "$(lcn-viewstub digest --format 1 --platform ${stubPlatform} "$view")" ] || {
        echo "FATAL: $stub is not the stub of $view" >&2; exit 1; }
      logos-qml-check --view-dir "$(find "$dir/variants" -mindepth 2 -maxdepth 2 -type d -name "$view")"
      echo "$(jq -r '"\(.package) \(.version) \(.variants)"' stage.json), view $view"
    done
  '';

  stagesOf = number: pkgs.runCommand "basecamp-catalogue-stages" { inherit number; } ''
    mkdir "$out"
    ln -s ${apart}/* "$out/"
    echo "$number" > "$out/COMMIT"
  '';
  testStages = stagesOf "none, for tests";

  make = pkgs.writeShellApplication {
    name = "make-catalogue";
    runtimeInputs = tools;
    text = ''exec bash ${./.}/make-catalogue.sh "$@"'';
  };

  testCatalogue = pkgs.runCommand "basecamp-test-catalogue" { nativeBuildInputs = tools; } ''
    bash ${./.}/make-catalogue.sh --out "$out" --pub ${./test.pub} --key ${./test.key} ${testStages}
  '';
in
{
  stages = stagesOf commit;
  inherit testStages make testCatalogue;

  # What a release waits for. It fails while `key.pub` is the test key.
  releaseKey = pkgs.runCommand "basecamp-catalogue-key-release" { } ''
    bash ${./.}/release-key.sh ${./key.pub}
    cp ${./key.pub} "$out"
  '';

  test = pkgs.runCommand "basecamp-catalogue-test" { nativeBuildInputs = tools; } ''
    set -euo pipefail
    fail() { echo "FAIL: $*" >&2; exit 1; }
    make() { bash ${./.}/make-catalogue.sh "$@"; }
    check() { bash ${./.}/check-catalogue.sh "$@"; }
    # refused WORDS COMMAND...: it fails, and for this reason.
    refused() {
      local words="$1"; shift
      if "$@" > refused.log 2>&1; then fail "not refused ($words): $*"; fi
      grep -qF -- "$words" refused.log || { cat refused.log; fail "refused, but not for: $words"; }
      echo "refused as it should be: $(grep -F -m 1 -- "$words" refused.log)"
    }
    key=(--pub ${./test.pub} --key ${./test.key})
    commit=0123456789abcdef0123456789abcdef01234567
    apps=(logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui)

    echo "== The key's two halves belong together =="
    [ "$(cut -d' ' -f2 ${./test.pub})" = "$(cut -c97-192 ${./test.key})" ] || fail "test.pub is not the public half of test.key"

    echo "== The test catalogue: the six apps, each object under its digest =="
    check lcn-pkg ${./test.pub} ${testCatalogue} "''${apps[@]}"
    [ "$(ls ${testCatalogue}/objects | wc -l)" -eq 7 ] || fail "not six packages and the document"
    for object in ${testCatalogue}/objects/*; do
      [ "$(b3sum --no-names "$object")" = "$(basename "$object")" ] || fail "$object is not under its digest"
    done
    grep -q 'FOR TESTS ONLY' ${testCatalogue}/README.txt || fail "README.txt does not say that it is for tests"
    # install_trust_test holds Basecamp to the same one.
    grep -qx 'Fingerprint:     4DC4 C845 7572 E87C' ${testCatalogue}/README.txt || fail "another fingerprint than Basecamp's"
    cat ${testCatalogue}/README.txt

    echo "== Two systems in one package: this one, and one that is made up from the same files =="
    app=${pkgs.lib.removeSuffix "-app-lgx" one.pname}
    mkdir -p here there/$app
    cp -r --no-preserve=mode ${testStages}/$app/ here/
    echo "$commit" | tee here/COMMIT > there/COMMIT
    from=$(ls here/$app/variants)
    if [ "$from" = darwin-aarch64 ]; then to=linux-x86_64; else to=darwin-aarch64; fi
    cp -r here/$app/variants there/$app/
    mv there/$app/variants/$from there/$app/variants/$to
    sed "s/\"$from\"/\"$to\"/; s/\"os\": \"''${from%%-*}\"/\"os\": \"''${to%%-*}\"/; s/\"architecture\": \"''${from#*-}\"/\"architecture\": \"''${to#*-}\"/" \
      ${one}/staged/manifest.edn > other.edn
    lcn-pkg manifest build other.edn --variants:there/$app/variants --out:there/$app/manifest.cbor
    make --out both "''${key[@]}" here there | tee said
    for one in "$(b3sum --no-names here/$app/manifest.cbor)  $from  $app" "$(b3sum --no-names there/$app/manifest.cbor)  $to  $app"; do
      grep -qxF "  $one" said || fail "it does not say: $one"
    done
    make --list there here > said
    grep -qxF "  $(b3sum --no-names here/$app/manifest.cbor)  $from  $app" said || fail "no list without a key"
    [ "$(ls both/objects | wc -l)" -eq 2 ] || fail "two systems did not give one package"
    check --platform "''${from/-//}" --platform "''${to/-//}" lcn-pkg ${./test.pub} both $app
    refused 'no variant is compatible with windows/x86_64' check --platform windows/x86_64 lcn-pkg ${./test.pub} both $app

    echo "== What is refused =="
    refused 'is there already' make --out both "''${key[@]}" here
    cp -r there others
    cp ${testStages}/COMMIT others/
    refused 'has not the same apps' make --out x "''${key[@]}" ${testStages} others
    refused "others is of the commit none, for tests, and here of $commit" make --out x "''${key[@]}" here others
    rm others/COMMIT
    refused 'others has no COMMIT' make --out x "''${key[@]}" here others
    refused 'duplicate variant id' make --out x "''${key[@]}" here here
    cp -r here changed
    echo >> "$(find changed/$app/variants -name Main.qml)"
    refused 'hash mismatch' make --out x "''${key[@]}" changed
    lcn-pkg keygen --out:other.key > /dev/null
    refused 'the signature does not verify' make --out x --pub ${./test.pub} --key other.key here
    test ! -e x || fail "a catalogue that was refused was written"
    refused 'and not exactly' check lcn-pkg ${./test.pub} both $app another-app
    refused 'the signer is not authorized for this package name' check lcn-pkg ${./test.pub} ${testCatalogue} $app
    cp -r --no-preserve=mode both damaged
    for object in damaged/objects/*; do
      if ! cmp -s "$object" damaged/catalog.cbor; then printf 'damaged!' | dd of="$object" bs=1 seek=5000 conv=notrunc status=none; fi
    done
    refused 'invalid-package' check lcn-pkg ${./test.pub} damaged $app

    echo "== A release is not built with the test key =="
    refused 'holds the test key' bash ${./.}/release-key.sh ${./test.pub}
    other=$(cut -c97-192 other.key)
    echo "logos-basecamp-test $other" > same-kid.pub
    refused 'holds the test key' bash ${./.}/release-key.sh same-kid.pub
    echo "a-publisher $(cut -d' ' -f2 ${./test.pub})" > same-key.pub
    refused 'holds the test key' bash ${./.}/release-key.sh same-key.pub
    echo "a-publisher $other" > own.pub
    bash ${./.}/release-key.sh own.pub

    # A catalogue of another publisher does not call itself one for tests.
    make --out own --pub own.pub --key other.key here
    if grep -q 'FOR TESTS ONLY' own/README.txt; then fail "a publisher's own catalogue says that it is for tests"; fi
    cp -r here dirty
    echo "$commit-dirty" > dirty/COMMIT
    refused 'were not built from a commit' make --out x --pub own.pub --key other.key dirty
    touch "$out"
  '';
}
