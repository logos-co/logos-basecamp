# [G1202] glibc-repoint-test (Linux): nix/glibc-repoint.py on 26.11's own files and on toy libraries, and the
# changed files loaded by the real loader.
#
#   - 26.11's libsqlite3 and libQt6Qml: exactly one version record changes, inside .gnu.version_r; cosh and
#     sinh then name the older version and no GLIBC_2.44 need is left.
#   - The loader: the changed libsqlite3 runs `select cosh(1), sinh(1), …` under Nix's own Python, gets the
#     values measured on Ubuntu 26.04 (scripts/sqlite-cosh.py --check), and
#     LD_DEBUG=bindings shows cosh and sinh bound at the older version (GLIBC_2.2.5 on x86-64, GLIBC_2.17 on
#     aarch64). The changed libQt6Qml loads with every symbol bound (LD_BIND_NOW). A name check alone cannot
#     see a wrong hash, so the control is the changed libsqlite3 with one bit of that hash flipped: the
#     loader must refuse it.
#   - Toy libraries, built here against a stand-in libm that has cosh, sinh and tanh at both versions: the
#     step changes the one that asks only for cosh and sinh at GLIBC_2.44, and refuses another function at
#     GLIBC_2.44, two records for GLIBC_2.44, no record for the older version, and version needs that the
#     section table does not show. It leaves alone a file that asks no versions, or nothing of libm at
#     GLIBC_2.44.
{ pkgs }:
let
  inherit (pkgs) lib;
  older = {
    x86_64 = "GLIBC_2.2.5";
    aarch64 = "GLIBC_2.17";
  }.${pkgs.stdenv.hostPlatform.parsed.cpu.name};
  sqlite = lib.getLib pkgs.sqlite;
  qml = lib.getLib pkgs.qt6.qtdeclarative;
in
pkgs.runCommand "logos-basecamp-glibc-repoint-test" {
  nativeBuildInputs = [ pkgs.python3 pkgs.binutils pkgs.stdenv.cc ];
} ''
  set -euo pipefail
  repoint() { python3 ${./glibc-repoint.py} "$@"; }
  edit() { python3 ${./glibc-repoint-test.py} "$@"; }
  fail() { echo "FAIL: $*" >&2; exit 1; }
  one() {  # <folder> <name pattern>: the one regular file
    local f; f=$(find "$1" -maxdepth 1 -type f -name "$2")
    [ "$(printf '%s\n' "$f" | sed '/^$/d' | wc -l)" = 1 ] || fail "not exactly one $2 in $1: $f"
    echo "$f"
  }
  needs() {  # <file>: the version needs section of readelf -V
    readelf -W -V "$1" | awk '/^Version needs section/ { n = 1 } n'
  }
  bound() {  # <bindings log> <file name> <symbol>: the versions it was bound at, from libm
    { grep -F "binding file " "$1" | grep -F "/$2 " | grep -E "/libm\.so\.6 .*symbol .$3. " \
      | grep -oE "\[GLIBC_[0-9.]+\]" || true; } | sort -u | paste -sd' '
  }
  mkdir -p work && cd work

  echo "== 26.11's own files"
  sq=$(one ${sqlite}/lib 'libsqlite3.so.*')
  qf=$(one ${qml}/lib 'libQt6Qml.so.*')
  for f in "$sq" "$qf"; do
    b=$(basename "$f")
    cp "$f" "$b" && chmod u+w "$b"
    said=$(repoint "$b" "$b.new")
    echo "$said"
    [ "$said" = "$b: cosh, sinh: GLIBC_2.44 -> ${older}" ] || fail "$b: $said"
    changed=$(diff <(needs "$b") <(needs "$b.new") | grep -E '^[<>]' || true)
    [ "$(grep -c '^<' <<< "$changed")" = 1 ] && [ "$(grep -c '^>' <<< "$changed")" = 1 ] \
      && grep -q '^<.*Name: GLIBC_2\.44 ' <<< "$changed" \
      && grep -q '^>.*Name: ${lib.escapeRegex older} ' <<< "$changed" \
      || fail "$b: not exactly one record, GLIBC_2.44 to ${older}: $changed"
    refs=$(objdump -p "$b.new" | awk '/^Version References:/ { r = 1 } r')
    [ -n "$refs" ] && ! grep -q 'GLIBC_2\.44' <<< "$refs" || fail "$b: a GLIBC_2.44 need is left"
    syms=$(readelf -W --dyn-syms "$b.new" | grep -oE ' (cosh|sinh)@[A-Z_0-9.]+' | sort -u | paste -sd' ')
    [ "$syms" = " cosh@${older}  sinh@${older}" ] || fail "$b: cosh and sinh are $syms"
    range=$(readelf -S -W "$b" | awk '{ for (i = 1; i <= NF; i++) if ($i == ".gnu.version_r") print $(i + 3), $(i + 4) }')
    read -r off size <<< "$range"
    off=$((16#$off)); size=$((16#$size))
    bytes=$({ cmp -l "$b" "$b.new" || true; } | awk -v lo=$off -v hi=$((off + size)) '
      { n++; if ($1 - 1 < lo || $1 - 1 >= hi) away++ } END { print n + 0, away + 0 }')
    read -r n away <<< "$bytes"
    [ "$n" -gt 0 ] && [ "$away" = 0 ] || fail "$b: $n bytes differ, $away of them outside .gnu.version_r"
    echo "  one record, GLIBC_2.44 -> ${older}; $n bytes differ, all inside .gnu.version_r; $syms"
  done

  echo "== the real loader"
  s=$(basename "$sq")
  probe() {  # <file> <log folder>
    mkdir -p "$2"
    LD_DEBUG=bindings LD_DEBUG_OUTPUT="$2/b" python3 ${../scripts/sqlite-cosh.py} --check "$PWD/$1"
  }
  before=$(probe "$s" before) || fail "26.11's own $s does not load: $before"
  after=$(probe "$s.new" after) || fail "the changed $s does not load: $after"
  cat before/b.* > before.log; cat after/b.* > after.log
  echo "  26.11's own: $before; cosh $(bound before.log "$s" cosh), sinh $(bound before.log "$s" sinh)"
  echo "  changed:     $after; cosh $(bound after.log "$s.new" cosh), sinh $(bound after.log "$s.new" sinh)"
  [ "$(bound before.log "$s" cosh) $(bound before.log "$s" sinh)" = "[GLIBC_2.44] [GLIBC_2.44]" ] \
    || fail "26.11's own $s did not bind cosh and sinh at GLIBC_2.44"
  [ "$(bound after.log "$s.new" cosh) $(bound after.log "$s.new" sinh)" = "[${older}] [${older}]" ] \
    || fail "the changed $s did not bind cosh and sinh at ${older}"
  edit flip-hash "$s" "$s.new" "$s.badhash"
  set +e; bad=$(python3 ${../scripts/sqlite-cosh.py} "$PWD/$s.badhash"); rc=$?; set -e
  echo "  one bit of the hash flipped: exit $rc, $bad"
  [ "$rc" = 2 ] && grep -q "version .${older}. not found" <<< "$bad" || fail "the loader took a wrong hash"
  q=$(basename "$qf")
  mkdir -p qml
  LD_BIND_NOW=1 LD_DEBUG=bindings LD_DEBUG_OUTPUT=qml/b python3 -c 'import ctypes, sys; ctypes.CDLL(sys.argv[1])' "$PWD/$q.new" \
    || fail "the changed $q does not load"
  cat qml/b.* > qml.log
  echo "  changed $q loads with every symbol bound; cosh $(bound qml.log "$q.new" cosh), sinh $(bound qml.log "$q.new" sinh)"
  [ "$(bound qml.log "$q.new" cosh) $(bound qml.log "$q.new" sinh)" = "[${older}] [${older}]" ] \
    || fail "the changed $q did not bind cosh and sinh at ${older}"
  rm -rf before after qml ./*.log

  echo "== toy libraries against a stand-in libm"
  mkdir standin
  cat > standin/m.c <<'EOF'
  #define BOTH(f, n) double f##_old(double x) { return n; } double f##_new(double x) { return -n; }
  BOTH(cosh, 1) BOTH(sinh, 2) BOTH(tanh, 3)
  double exp(double x) { return 4; }
  __asm__(".symver cosh_old, cosh@" OLD);
  __asm__(".symver cosh_new, cosh@@GLIBC_2.44");
  __asm__(".symver sinh_old, sinh@" OLD);
  __asm__(".symver sinh_new, sinh@@GLIBC_2.44");
  __asm__(".symver tanh_old, tanh@" OLD);
  __asm__(".symver tanh_new, tanh@@GLIBC_2.44");
  EOF
  printf '%s { global: exp; };\nGLIBC_2.44 { } %s;\n' ${older} ${older} > standin/m.map
  cc -shared -fPIC -fno-builtin -DOLD='"${older}"' -Wl,-soname,libm.so.6 -Wl,--version-script=standin/m.map \
    standin/m.c -o standin/libm.so.6
  readelf -W --dyn-syms standin/libm.so.6 | grep -E ' (cosh|sinh|tanh|exp)@' | awk '{ print "  stand-in: " $NF }'
  toy() {  # <name> <functions…>: a library that calls them from the stand-in libm
    local name=$1; shift
    { echo 'double cosh(double), sinh(double), tanh(double), exp(double);'
      echo "double f(double x) { return 0 $(printf '+ %s(x) ' "$@"); }"; } > "$name.c"
    cc -shared -fPIC -fno-builtin "$name.c" standin/libm.so.6 -o "lib$name.so"
  }
  toy ok cosh sinh exp
  toy other cosh sinh tanh exp
  toy nokept cosh sinh
  toy expo exp
  edit twice libok.so ${older} libtwice.so
  edit drop-sections libok.so libnoshdr.so
  echo 'int g(int x) { return x + 1; }' > none.c
  cc -shared -fPIC -nostdlib none.c -o libnone.so

  said=$(repoint libok.so libok.so.new)
  [ "$said" = "libok.so: cosh, sinh: GLIBC_2.44 -> ${older}" ] && [ -e libok.so.new ] || fail "toy ok: $said"
  echo "  ok: $said"
  refused() {  # <toy> <reason>
    local said rc
    set +e; said=$(repoint "lib$1.so" "lib$1.so.new" 2>&1); rc=$?; set -e
    [ "$rc" != 0 ] && [ "$said" = "lib$1.so: refused: $2" ] && [ ! -e "lib$1.so.new" ] \
      || fail "toy $1: exit $rc, $said"
    echo "  $1: $said"
  }
  refused other "GLIBC_2.44 is asked for ['cosh', 'sinh', 'tanh']"
  refused twice "2 records for GLIBC_2.44, 0 for ${older}"
  refused nokept "1 records for GLIBC_2.44, 0 for ${older}"
  refused noshdr "the loader reads version needs here that the section table does not show"
  left() {  # <toy> <what it says>
    local said; said=$(repoint "lib$1.so" "lib$1.so.new")
    [ "$said" = "lib$1.so: $2" ] && [ ! -e "lib$1.so.new" ] || fail "toy $1: $said"
    echo "  $1: $said"
  }
  left none "asks for no symbol versions"
  left expo "asks nothing of libm at GLIBC_2.44"
  echo "glibc-repoint-test: passed" | tee $out
''
