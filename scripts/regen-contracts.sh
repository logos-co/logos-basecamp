#!/usr/bin/env bash
# Regenerates `contracts/basecamp_shell.cddl` (with computed `_implements` roots)
# and `contracts/generated/*` from:
#   - `contracts/basecamp_shell_link.cddl`, whose methods in `contracts/kept/` never change their shape
#   - `contracts/basecamp_shell_config.cddl`
#   - `${CONSENT_PROMPT_CDDL}` / `${CONSENT_PROMPT_ROOT_FILE}` / `${CONSENT_PROMPT_LCNBD}`
#
# Never hand-types any contract or configuration schema root (`G1260`, `G1170`).
set -euo pipefail

REPO_ROOT="${1:?usage: regen-contracts.sh <repo-root> <consent-prompt-cddl> <consent-prompt-root-file> <consent-prompt-lcnbd>}"
CONSENT_CDDL="${2:?missing consent-prompt-cddl}"
CONSENT_ROOT_FILE="${3:?missing consent-prompt-root-file}"
CONSENT_LCNBD="${4:?missing consent-prompt-lcnbd}"

OUT_DIR="${REPO_ROOT}/contracts/generated"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

CONSENT_ROOT=$(tr -d '\r\n' < "${CONSENT_ROOT_FILE}")
if ! [[ "${CONSENT_ROOT}" =~ ^[0-9a-f]{64}$ ]]; then
  echo "regen-contracts.sh: invalid consent_prompt root: '${CONSENT_ROOT}'" >&2
  exit 1
fi
printf '%s\n' "${CONSENT_ROOT}" > "${OUT_DIR}/consent_prompt.root"

# 1. Describe `basecamp_shell_link` interface contract and extract its exact root & schema_response.
lcn-common describe --out:"${OUT_DIR}" "${REPO_ROOT}/contracts/basecamp_shell_link.cddl"
LINK_ROOT=$(python3 - "${OUT_DIR}/basecamp_shell_link.lcnbd" <<'PY'
import sys
d = open(sys.argv[1], "rb").read()
def dec(p=0):
    b = d[p]; p += 1; m, a = b >> 5, b & 31
    def ru(a, p):
        if a < 24: return a, p
        if a == 24: return d[p], p + 1
        if a == 25: return int.from_bytes(d[p:p+2], 'big'), p + 2
        if a == 26: return int.from_bytes(d[p:p+4], 'big'), p + 4
        return int.from_bytes(d[p:p+8], 'big'), p + 8
    if m == 0: return ru(a, p)
    if m == 1: v, p = ru(a, p); return -1 - v, p
    if m == 2: n, p = ru(a, p); return d[p:p+n], p + n
    if m == 3: n, p = ru(a, p); return d[p:p+n].decode('utf-8'), p + n
    if m == 4:
        n, p = ru(a, p); arr = []
        for _ in range(n): v, p = dec(p); arr.append(v)
        return arr, p
    if m == 5:
        n, p = ru(a, p); mp = {}
        for _ in range(n): k, p = dec(p); v, p = dec(p); mp[k] = v
        return mp, p
    return (False if a == 20 else True if a == 21 else None), p
v, _ = dec()
for doc in v["documents"]:
    if doc.get("place") == "primary":
        print(doc["root"].hex())
        sys.exit(0)
sys.exit("primary document not found in basecamp_shell_link.lcnbd")
PY
)
printf '%s\n' "${LINK_ROOT}" > "${OUT_DIR}/basecamp_shell_link.root"

# 2. Emit `contracts/basecamp_shell.cddl` referencing computed roots ONLY.
IMPLEMENTS=$(printf "  h'%s',\n" "${CONSENT_ROOT}" "${LINK_ROOT}" | LC_ALL=C sort)   # in ascending order [SPEC INTERFACE]
cat > "${REPO_ROOT}/contracts/basecamp_shell.cddl" <<EOF
; -- metadata --
_module = "basecamp_shell"
_implements = [
${IMPLEMENTS}
]

; Primary contract for Logos Basecamp's shell module (G1260).
; Generated _implements roots are verified by the generated-current check;
; never hand-edit the hex roots above.

basecamp_shell.shell_status_request = {}

basecamp_shell.shell_status_response = {
  ready: bool,
  mode: "managed" / "external" / "remote",
}
EOF

# 3. Describe `basecamp_shell` with both implemented interfaces and its protected configuration schema.
lcn-common describe \
  --out:"${OUT_DIR}" \
  --interface:"${CONSENT_CDDL}" \
  --interface:"${REPO_ROOT}/contracts/basecamp_shell_link.cddl" \
  --configuration:"${REPO_ROOT}/contracts/basecamp_shell_config.cddl" \
  --configuration-root:basecamp_shell_config.config \
  "${REPO_ROOT}/contracts/basecamp_shell.cddl"

# 4. Extract `basecamp_shell.root`, `basecamp_shell.configuration-declaration.cbor`,
#    and `basecamp_shell_link.schema.cbor` + `basecamp_shell_link_methods.json` from the `.lcnbd`s!
KEPT_DIR=$(mktemp -d)
trap 'rm -rf "${KEPT_DIR}"' EXIT
lcn-common describe --out:"${KEPT_DIR}" "${REPO_ROOT}/contracts/kept/basecamp_shell_link.cddl"
python3 - "${OUT_DIR}/basecamp_shell.lcnbd" "${OUT_DIR}/basecamp_shell_link.lcnbd" "${OUT_DIR}" \
  "${KEPT_DIR}/basecamp_shell_link.lcnbd" <<'PY'
import json, os, sys

def dec(d, p=0):
    b = d[p]; p += 1; m, a = b >> 5, b & 31
    def ru(a, p):
        if a < 24: return a, p
        if a == 24: return d[p], p + 1
        if a == 25: return int.from_bytes(d[p:p+2], 'big'), p + 2
        if a == 26: return int.from_bytes(d[p:p+4], 'big'), p + 4
        return int.from_bytes(d[p:p+8], 'big'), p + 8
    if m == 0: return ru(a, p)
    if m == 1: v, p = ru(a, p); return -1 - v, p
    if m == 2: n, p = ru(a, p); return d[p:p+n], p + n
    if m == 3: n, p = ru(a, p); return d[p:p+n].decode('utf-8'), p + n
    if m == 4:
        n, p = ru(a, p); arr = []
        for _ in range(n): v, p = dec(d, p); arr.append(v)
        return arr, p
    if m == 5:
        n, p = ru(a, p); mp = {}
        for _ in range(n): k, p = dec(d, p); v, p = dec(d, p); mp[k] = v
        return mp, p
    return (False if a == 20 else True if a == 21 else None), p

def head(m, n):
    if n < 24: return bytes([(m << 5) | n])
    if n < 256: return bytes([(m << 5) | 24, n])
    if n < 65536: return bytes([(m << 5) | 25]) + n.to_bytes(2, 'big')
    return bytes([(m << 5) | 26]) + n.to_bytes(4, 'big')

def enc(v):
    if isinstance(v, bool): return bytes([0xf5 if v else 0xf4])
    if isinstance(v, int):
        if v >= 0: return head(0, v)
        return head(1, -1 - v)
    if isinstance(v, bytes): return head(2, len(v)) + v
    if isinstance(v, str): b = v.encode('utf-8'); return head(3, len(b)) + b
    if isinstance(v, list): return head(4, len(v)) + b"".join(enc(x) for x in v)
    if isinstance(v, dict):
        it = sorted(((enc(k), enc(val)) for k, val in v.items()), key=lambda kv: (len(kv[0]), kv[0]))
        return head(5, len(it)) + b"".join(k + val for k, val in it)
    raise TypeError(type(v))

shell_desc, _ = dec(open(sys.argv[1], "rb").read())
link_desc, _ = dec(open(sys.argv[2], "rb").read())
out_dir = sys.argv[3]

# Primary root of basecamp_shell
for doc in shell_desc["documents"]:
    if doc.get("place") == "primary":
        with open(os.path.join(out_dir, "basecamp_shell.root"), "w", encoding="utf-8") as f:
            f.write(doc["root"].hex() + "\n")
        break

# Protected configuration declaration CBOR (`logos.module_configuration`, no default, no live_reconfiguration)
cfg = shell_desc["configuration"]
cfg_doc = cfg["document"]
cfg_root_decl = next(d for d in cfg_doc["declarations"] if d["name"] == cfg["root"])
cfg_decl = {
    "schema": {
        "document": cfg_doc["source"],
        "root": cfg["root"],
        "schema_commitment": {
            "commitment_model": cfg_doc["model_id"],
            "hash_profile": "logos.hash-profile.2026-08.choice-index",
            "hash_suite": "logos.hash-suite.blake3-256",
            "schema_root": cfg_doc["root"],
            "schema_subtree_root": cfg_root_decl["subtree"],
        },
    }
}
with open(os.path.join(out_dir, "basecamp_shell.configuration-declaration.cbor"), "wb") as f:
    f.write(enc(cfg_decl))

# Method declaration roots of `basecamp_shell_link` (for exact CA policy rules — zero hand-typed roots!)
link_primary = next(doc for doc in link_desc["documents"] if doc.get("place") == "primary")
link_schema_resp = {
    "schema": link_primary["source"],
    "interface_schemas": [],
    "supporting_schemas": [],
}
with open(os.path.join(out_dir, "basecamp_shell_link.schema.cbor"), "wb") as f:
    f.write(enc(link_schema_resp))

def methods_of(doc):
    return {decl["name"].rsplit(".", 1)[-1]: decl["subtree"].hex() for decl in doc.get("declarations", [])
            if decl.get("kind") == "method" and isinstance(decl.get("subtree"), bytes)}

methods = methods_of(link_primary)
if sorted(methods.keys()) != ["open_link", "other_version_started", "session_renewed", "wait_window"]:
    sys.exit(f"unexpected basecamp_shell_link methods: {methods}")

# A launcher of another package calls these two by the root that the running shell has: their shape stays.
# A method's own root names its request and its response, and says nothing of what is in them: so all are compared.
kept_desc, _ = dec(open(sys.argv[4], "rb").read())
kept = next(doc for doc in kept_desc["documents"] if doc.get("place") == "primary")
if sorted(methods_of(kept)) != ["open_link", "wait_window"]:
    sys.exit(f"unexpected methods in contracts/kept: {methods_of(kept)}")
now = {decl["name"]: decl for decl in link_primary["declarations"]}
changed = [decl["name"] for decl in kept["declarations"] if now.get(decl["name"]) != decl]
if changed:
    sys.exit(f"basecamp_shell_link: {', '.join(changed)} changed. Another package's launcher calls it: "
             "leave it as it is in contracts/kept, and give the new shape a new name")
with open(os.path.join(out_dir, "basecamp_shell_link_meta.json"), "w", encoding="utf-8") as f:
    json.dump({
        "contract_root": link_primary["root"].hex(),
        "methods": methods,
        "unmarked_root": kept["root"].hex(),   # of every shell from before the session's mark
    }, f, indent=2, sort_keys=True)
    f.write("\n")
PY

# 5. Render C++ bindings (`--async-api` for `basecamp_shell` provider; client headers for callers/tests).
logos-cpp-gen render "${OUT_DIR}/basecamp_shell.lcnbd" --out:"${OUT_DIR}" --async-api
logos-cpp-gen render "${OUT_DIR}/basecamp_shell_link.lcnbd" --out:"${OUT_DIR}" --client
logos-cpp-gen render "${CONSENT_LCNBD}" --out:"${OUT_DIR}" --client

echo "regen-contracts.sh: generated basecamp_shell (consent=${CONSENT_ROOT}, link=${LINK_ROOT})"
