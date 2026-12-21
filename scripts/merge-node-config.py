#!/usr/bin/env python3
"""Merge Basecamp's `--config-only` daemon-config.cbor with `lcn-node`'s
protocol modules (`storage`, `lez_rln`, `rln`, `membership_alloc`, `delivery`,
`blockchain`, `openmetrics`) plus `chat_module`, `lez_core`, and
`lez_indexer_module`.

Also writes a JSON metadata file (`--roots-out`) containing the extracted
contract and narrowed method roots so `scripts/run-full-stack.sh` can issue
online least-privilege grants via `logosctl grant issue` without hand-typed
hex constants.
"""

from __future__ import annotations

import argparse
import copy
import json
import os
import platform
import subprocess
import sys
from pathlib import Path
from typing import Any

import cbor2


COMMITMENT_MODEL = "logos.commitment-model.2026-10"
HASH_PROFILE = "logos.hash-profile.2026-08.choice-index"
HASH_SUITE = "logos.hash-suite.blake3-256"


def _cbor_head(major: int, n: int) -> bytes:
    mt = major << 5
    if n < 24:
        return bytes([mt | n])
    if n < 256:
        return bytes([mt | 24, n])
    if n < 65536:
        return bytes([mt | 25]) + n.to_bytes(2, "big")
    if n < (1 << 32):
        return bytes([mt | 26]) + n.to_bytes(4, "big")
    return bytes([mt | 27]) + n.to_bytes(8, "big")


def encode_cbor_det(v: Any) -> bytes:
    """RFC 8949 section 4.2.1 deterministic CBOR encoder."""
    if isinstance(v, bool):
        return b"\xf5" if v else b"\xf4"
    if v is None:
        return b"\xf6"
    if isinstance(v, (int, bytes, str)):
        return cbor2.dumps(v, canonical=True)
    if isinstance(v, list):
        hdr = _cbor_head(4, len(v))
        return hdr + b"".join(encode_cbor_det(x) for x in v)
    if isinstance(v, dict):
        items = [(encode_cbor_det(k), encode_cbor_det(val)) for k, val in v.items()]
        items.sort(key=lambda kv: kv[0])
        hdr = _cbor_head(5, len(items))
        return hdr + b"".join(k + val for k, val in items)
    raise TypeError(f"unsupported CBOR type: {type(v)}")


def sort_set(xs: list[Any]) -> list[Any]:
    """Sort and deduplicate a CBOR set array by canonical encoded bytes."""
    seen: dict[bytes, Any] = {}
    for x in xs:
        enc = encode_cbor_det(x)
        if enc not in seen:
            seen[enc] = x
    return [seen[k] for k in sorted(seen.keys())]


def schema_commitment(root_bytes: bytes) -> dict[str, Any]:
    return {
        "commitment_model": COMMITMENT_MODEL,
        "hash_profile": HASH_PROFILE,
        "hash_suite": HASH_SUITE,
        "schema_root": root_bytes,
    }


def blake3_file(b3sum_bin: str, path: Path) -> bytes:
    out = subprocess.check_output([b3sum_bin, "--no-names", str(path)], text=True).strip()
    return bytes.fromhex(out)


def lcnbd_root(path: Path) -> bytes:
    with path.open("rb") as f:
        doc = cbor2.load(f)
    raw = doc["documents"][0]["root"]
    return bytes.fromhex(raw) if isinstance(raw, str) else bytes(raw)


def find_module_lib(pkg_dir: Path, stem: str) -> Path:
    ext = "dylib" if platform.system() == "Darwin" else "so"
    candidates = [
        pkg_dir / "lib" / f"lib{stem}.{ext}",
        pkg_dir / "lib" / f"{stem}.{ext}",
    ]
    for c in candidates:
        if c.exists():
            return c
    raise FileNotFoundError(f"library {stem}.{ext} not found under {pkg_dir}/lib")


def provider_access_scope(
    root: bytes,
    actions: list[str],
    providers: list[str] | None = None,
    methods: list[bytes] | None = None,
) -> dict[str, Any]:
    sc: dict[str, Any] = {
        "actions": sort_set(actions),
        "contract": schema_commitment(root),
        "kind": "provider-access",
    }
    if providers is not None:
        sc["providers"] = {"instances": sort_set(providers)}
    if methods is not None:
        sc["access"] = {"methods": sort_set(methods)}
    return sc


def client_scopes(root: bytes, providers: list[str]) -> list[dict[str, Any]]:
    return [
        provider_access_scope(root, ["discover"], None),
        provider_access_scope(
            root,
            ["call", "establish-route", "renew-route", "subscribe-event"],
            providers,
        ),
    ]


def allow_for_instance(inst_name: str, scopes: list[dict[str, Any]]) -> dict[str, Any]:
    return {
        "kind": "allow",
        "scopes": sort_set(scopes),
        "subject": {"instances": [inst_name]},
    }


def extract_blockchain_wallet_ro_methods(blockchain_mod: dict[str, Any]) -> list[str]:
    """Extract the 5 read-only blockchain v3 method subtree roots for lez_wallet_ui_backend."""
    wanted = {
        "blockchain.balance",
        "blockchain.cryptarchia_info",
        "blockchain.known_addresses",
        "blockchain.network_info",
        "blockchain.node_info",
    }
    lib_path = Path(blockchain_mod["implementation"]["artifact"]["local_path"])
    lcnbd_path = lib_path.parent.parent / "share" / "logos-blockchain-module" / "blockchain_module.lcnbd"
    if not lcnbd_path.exists():
        raise FileNotFoundError(f"missing blockchain_module.lcnbd at {lcnbd_path}")
    with lcnbd_path.open("rb") as f:
        doc = cbor2.load(f)
    found: dict[str, str] = {}
    for decl in doc["documents"][0].get("declarations", []):
        if decl.get("kind") == "method" and decl.get("name") in wanted:
            sub = decl["subtree"]
            found[decl["name"]] = sub.hex() if isinstance(sub, bytes) else str(sub)
    missing = sorted(wanted - set(found.keys()))
    if missing:
        raise KeyError(f"missing read-only blockchain method roots in {lcnbd_path}: {missing}")
    return [found[name] for name in sorted(wanted)]


def extract_basecamp_roots(bc: dict[str, Any]) -> dict[str, Any]:
    """Read consent_prompt and narrowed intents_module roots from Basecamp's own config."""
    out: dict[str, Any] = {}
    mods = {m["instance"]: m for m in bc.get("modules", [])}

    # Find shell's consent_prompt implemented contract root from lcn_call's issue rule.
    for rule in bc.get("policy", {}).get("rules", []):
        if rule.get("kind") != "issue":
            continue
        if rule.get("subject", {}).get("instances") != ["lcn_call"]:
            continue
        for sc in rule.get("scopes", []):
            if sc.get("kind") != "provider-access":
                continue
            provs = sc.get("providers", {}).get("instances", [])
            root_hex = sc["contract"]["schema_root"].hex()
            if provs == ["shell"]:
                out["consent_prompt"] = root_hex
            elif provs == ["intents"] and "access" in sc and "methods" in sc["access"]:
                out["intents_module"] = root_hex
                out["intents_app_methods"] = [m.hex() for m in sc["access"]["methods"]]

    if "intents_module" not in out and "intents" in mods:
        out["intents_module"] = mods["intents"]["primary_contract"]["schema_root"].hex()
        out["intents_app_methods"] = []

    return out


def extract_roots_only(bc_cfg_path: Path, roots_out: Path) -> None:
    with bc_cfg_path.open("rb") as f:
        bc = cbor2.load(f)
    roots = extract_basecamp_roots(bc)
    roots_out.write_text(json.dumps(roots, indent=2) + "\n", encoding="utf-8")


def merge_configs(args: argparse.Namespace) -> None:
    with Path(args.basecamp_config).open("rb") as f:
        bc = cbor2.load(f)
    with Path(args.node_config).open("rb") as f:
        node = cbor2.load(f)

    rt = bc["runtime"]
    # Allow generous startup window for warm blockchain/node replay while keeping defaults reasonable.
    if rt.get("startup_deadline_ms", 0) < 300000:
        rt["startup_deadline_ms"] = 300000

    host_programs = list(rt.get("host_programs", []))
    if not any(hp.get("name") == "plain" for hp in host_programs):
        host_programs.append(
            {
                "env": sort_set(["HOME", "SSL_CERT_DIR", "SSL_CERT_FILE", "TMPDIR"]),
                "name": "plain",
                "path": args.module_host,
            }
        )
    rt["host_programs"] = host_programs
    rt["module_host"] = args.module_host

    node_mods = {m["instance"]: copy.deepcopy(m) for m in node.get("modules", [])}
    proto_instances = [
        "storage",
        "lez_rln",
        "rln",
        "membership_alloc",
        "delivery",
        "blockchain",
        "openmetrics",
    ]
    for inst in proto_instances:
        if inst not in node_mods:
            raise KeyError(f"expected protocol instance '{inst}' in lcn-node daemon-config.cbor")

    # Configure storage import/export roots if requested so Powerbox tests have a writable root.
    if args.files_dir:
        st_raw = node_mods["storage"].get("provisioned_configuration")
        if st_raw:
            st_obj = cbor2.loads(st_raw)
            files_cfg = st_obj.get("files", {})
            files_cfg["import_roots"] = [args.files_dir]
            files_cfg["export_roots"] = [args.files_dir]
            st_obj["files"] = files_cfg
            node_mods["storage"]["provisioned_configuration"] = encode_cbor_det(st_obj)

    roots_bytes: dict[str, bytes] = {
        inst: node_mods[inst]["primary_contract"]["schema_root"] for inst in proto_instances
    }

    existing_insts = {m["instance"] for m in bc.get("modules", [])}
    assignments = list(bc.get("host_program_assignments", []))
    start_list = list(bc.get("orchestration", {}).get("start", []))
    ordering = list(bc.get("ordering", []))
    initial_perms = list(bc.get("permissions", {}).get("initial", []))
    rules = list(bc.get("policy", {}).get("rules", []))

    ambient_perm = [
        {
            "constraints": b"\xa0",
            "permission": "logos-core-nim.host-ambient",
        }
    ]

    # Merge the 7 lcn-node modules.
    for inst in proto_instances:
        m = node_mods[inst]
        if inst not in existing_insts:
            bc["modules"].append(m)
            existing_insts.add(inst)
        if inst not in start_list:
            start_list.append(inst)
        assignments.append(
            {
                "instance": inst,
                "module": m["module"],
                "program": "plain",
            }
        )

    # Preserve lcn-node ordering (e.g. lez_rln -> rln -> delivery), permissions, and inter-module rules.
    for ord_entry in node.get("ordering", []):
        ordering.append(copy.deepcopy(ord_entry))
    for perm_entry in node.get("permissions", {}).get("initial", []):
        initial_perms.append(copy.deepcopy(perm_entry))
    for rule in node.get("policy", {}).get("rules", []):
        subj_insts = rule.get("subject", {}).get("instances", [])
        # Keep inter-protocol rules (`rln`, `delivery`, `openmetrics`, etc.); skip `lcn_call`
        # duplicates from lcn-node because Basecamp maintains its own `lcn_call` rule set.
        if subj_insts and subj_insts != ["lcn_call"] and subj_insts != ["logosctl"]:
            rules.append(copy.deepcopy(rule))

    # Optional extra protocol modules from logos-node-nim: chat, lez_core, lez_indexer.
    if args.chat_module_dir:
        chat_dir = Path(args.chat_module_dir)
        chat_root = lcnbd_root(chat_dir / "chat_module.lcnbd")
        chat_lib = find_module_lib(chat_dir, "chat_module")
        chat_cfg_decl = (chat_dir / "configuration-declaration.cbor").read_bytes()
        roots_bytes["chat"] = chat_root
        bc["modules"].append(
            {
                "configuration": chat_cfg_decl,
                "implementation": {
                    "artifact": {
                        "hash": blake3_file(args.b3sum, chat_lib),
                        "hash_suite": HASH_SUITE,
                        "id": "chat_module",
                        "local_path": str(chat_lib),
                    },
                    "placement": "process",
                    "strategy": "hosted_dynamic",
                },
                "instance": "chat",
                "module": "chat_module",
                "primary_contract": schema_commitment(chat_root),
                "provisioned_configuration": encode_cbor_det({"log_level": "info"}),
                "state_assignment": "chat",
            }
        )
        start_list.append("chat")
        ordering.append({"dependent": "chat", "prerequisite": "delivery"})
        assignments.append({"instance": "chat", "module": "chat_module", "program": "plain"})
        initial_perms.append({"instance": "chat", "module": "chat_module", "permissions": ambient_perm})
        rules.append(
            allow_for_instance(
                "chat",
                client_scopes(roots_bytes["delivery"], ["delivery"])
                + [
                    provider_access_scope(chat_root, ["publish-event"]),
                ],
            )
        )

    if args.lez_core_module_dir:
        lez_dir = Path(args.lez_core_module_dir)
        lez_root = lcnbd_root(lez_dir / "lez_core.lcnbd")
        lez_lib = find_module_lib(lez_dir, "lez_core")
        roots_bytes["lez_core"] = lez_root
        bc["modules"].append(
            {
                "implementation": {
                    "artifact": {
                        "hash": blake3_file(args.b3sum, lez_lib),
                        "hash_suite": HASH_SUITE,
                        "id": "lez_core",
                        "local_path": str(lez_lib),
                    },
                    "placement": "process",
                    "strategy": "hosted_dynamic",
                },
                "instance": "lez_core",
                "module": "lez_core",
                "primary_contract": schema_commitment(lez_root),
                "state_assignment": "lez_core",
            }
        )
        start_list.append("lez_core")
        assignments.append({"instance": "lez_core", "module": "lez_core", "program": "plain"})
        initial_perms.append({"instance": "lez_core", "module": "lez_core", "permissions": ambient_perm})
        rules.append(
            allow_for_instance(
                "lez_core",
                [provider_access_scope(lez_root, ["publish-event"])],
            )
        )

    if args.lez_indexer_module_dir:
        idx_dir = Path(args.lez_indexer_module_dir)
        idx_root = lcnbd_root(idx_dir / "lez_indexer_module.lcnbd")
        idx_lib = find_module_lib(idx_dir, "logos_lez_indexer_module")
        roots_bytes["lez_indexer"] = idx_root
        bc["modules"].append(
            {
                "implementation": {
                    "artifact": {
                        "hash": blake3_file(args.b3sum, idx_lib),
                        "hash_suite": HASH_SUITE,
                        "id": "lez_indexer_module",
                        "local_path": str(idx_lib),
                    },
                    "placement": "process",
                    "strategy": "hosted_dynamic",
                },
                "instance": "lez_indexer",
                "module": "lez_indexer_module",
                "primary_contract": schema_commitment(idx_root),
                "state_assignment": "lez_indexer",
            }
        )
        start_list.append("lez_indexer")
        if "lez_core" in roots_bytes:
            ordering.append({"dependent": "lez_indexer", "prerequisite": "lez_core"})
        assignments.append({"instance": "lez_indexer", "module": "lez_indexer_module", "program": "plain"})
        initial_perms.append(
            {"instance": "lez_indexer", "module": "lez_indexer_module", "permissions": ambient_perm}
        )
        idx_scopes = [provider_access_scope(idx_root, ["publish-event"])]
        if "lez_core" in roots_bytes:
            idx_scopes.extend(client_scopes(roots_bytes["lez_core"], ["lez_core"]))
        rules.append(allow_for_instance("lez_indexer", idx_scopes))

    # Extract blockchain extended contract scopes (operator/read classes) from lcn-node's lcn_call rule.
    bc_ext_roots: list[bytes] = [roots_bytes["blockchain"]]
    for ext in node_mods["blockchain"].get("extends", []):
        if ext["schema_root"] not in bc_ext_roots:
            bc_ext_roots.append(ext["schema_root"])

    blockchain_issue_scopes: list[dict[str, Any]] = []
    blockchain_class_contracts: list[dict[str, Any]] = []
    for r in node.get("policy", {}).get("rules", []):
        if r.get("subject", {}).get("instances") == ["lcn_call"] and r.get("kind") == "allow":
            for sc in r.get("scopes", []):
                if sc.get("kind") == "provider-access" and sc.get("contract", {}).get("schema_root") in bc_ext_roots:
                    blockchain_issue_scopes.append(copy.deepcopy(sc))
                    entry: dict[str, Any] = {
                        "contract": sc["contract"]["schema_root"].hex(),
                        "actions": list(sc.get("actions", [])),
                    }
                    if "access" in sc and "methods" in sc["access"]:
                        entry["methods"] = [m.hex() for m in sc["access"]["methods"]]
                    blockchain_class_contracts.append(entry)

    # Extend `lcn_call`'s `kind: "issue"` rule with all protocol contracts so online
    # `logosctl grant issue` can grant dynamically created `<app>_backend` instances (`TEST-C1`).
    extra_issue_scopes: list[dict[str, Any]] = []
    for inst in ["storage", "lez_rln", "rln", "membership_alloc", "delivery", "openmetrics", "chat", "lez_core", "lez_indexer"]:
        if inst in roots_bytes:
            extra_issue_scopes.extend(client_scopes(roots_bytes[inst], [inst]))
    # Blockchain primary + extended scopes
    extra_issue_scopes.extend(client_scopes(roots_bytes["blockchain"], ["blockchain"]))
    extra_issue_scopes.extend(blockchain_issue_scopes)
    for ext_r in bc_ext_roots:
        extra_issue_scopes.extend(client_scopes(ext_r, ["blockchain"]))

    found_issue_rule = False
    for rule in rules:
        if rule.get("kind") == "issue" and rule.get("subject", {}).get("instances") == ["lcn_call"]:
            rule["scopes"] = sort_set(list(rule.get("scopes", [])) + extra_issue_scopes)
            found_issue_rule = True
            break
    if not found_issue_rule:
        rules.append(
            {
                "kind": "issue",
                "scopes": sort_set(extra_issue_scopes),
                "subject": {"instances": ["lcn_call"]},
                "targets": {},
            }
        )

    bc["host_program_assignments"] = sort_set(assignments)
    bc["orchestration"]["start"] = start_list
    if ordering:
        bc["ordering"] = sort_set(ordering)
    if "permissions" not in bc:
        bc["permissions"] = {}
    bc["permissions"]["initial"] = sort_set(initial_perms)
    bc["policy"]["rules"] = sort_set(rules)

    out_path = Path(args.out)
    out_path.write_bytes(encode_cbor_det(bc))

    # Emit extracted roots JSON for online `logosctl grant issue`.
    roots_json = extract_basecamp_roots(bc)
    for k, v in roots_bytes.items():
        roots_json[k] = v.hex()
    roots_json["blockchain_ext_contracts"] = [r.hex() for r in bc_ext_roots]
    roots_json["blockchain_class_scopes"] = blockchain_class_contracts
    roots_json["blockchain_wallet_ro_methods"] = extract_blockchain_wallet_ro_methods(node_mods["blockchain"])
    if args.roots_out:
        Path(args.roots_out).write_text(json.dumps(roots_json, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description="Merge Basecamp and lcn-node daemon-config.cbor")
    parser.add_argument("--extract-roots-only", action="store_true", help="Only extract roots from --basecamp-config")
    parser.add_argument("--basecamp-config", required=True, help="Path to Basecamp --config-only daemon-config.cbor")
    parser.add_argument("--node-config", help="Path to lcn-node daemon-config.cbor")
    parser.add_argument("--module-host", help="Path to logos-module-host executable")
    parser.add_argument("--b3sum", default="b3sum", help="Path to b3sum binary")
    parser.add_argument("--chat-module-dir", help="Path to built chat-module package")
    parser.add_argument("--lez-core-module-dir", help="Path to built lez-core-module package")
    parser.add_argument("--lez-indexer-module-dir", help="Path to built lez-indexer-module package")
    parser.add_argument("--files-dir", help="Writable directory for storage import/export roots")
    parser.add_argument("--out", help="Output merged daemon-config.cbor path")
    parser.add_argument("--roots-out", help="Output JSON file of extracted contract/method roots")
    args = parser.parse_args()

    if args.extract_roots_only:
        if not args.roots_out:
            sys.exit("--roots-out is required with --extract-roots-only")
        extract_roots_only(Path(args.basecamp_config), Path(args.roots_out))
        return

    for req in ("node_config", "module_host", "out"):
        if not getattr(args, req):
            sys.exit(f"--{req.replace('_', '-')} is required")
    merge_configs(args)


if __name__ == "__main__":
    main()
