#!/usr/bin/env python3
"""Pipeline stage 2: derive the module manifest (modules.yaml) from the instance hierarchy and the rules.

  python -m pipeline.manifest hierarchy.json pipeline/rules_boom.yaml --config <CONFIG> -o modules.yaml [--specs DIR] [--compare modules.yaml]

With --specs the port counts/bit widths are filled from the stage-4 specs; --compare reports the semantic
differences from an existing manifest (ids, paths, classes, roles, children, port counts), ignoring notes.
"""
from __future__ import annotations
import argparse, json, re, sys
from pathlib import Path
import yaml
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from pipeline.hierarchy import walk

def derive(hier: dict, rules: dict, config: str, specs_dir: Path | None = None) -> dict:
    tap = set(rules["tap_classes"]); parents = set(rules.get("parent_classes", [])); absorb = set(rules.get("absorb_classes", []))
    root_path = rules["hierarchy_root_path"]; aliases = rules.get("path_aliases", {})
    def mk_id(path: str) -> str:
        rel = path[len(root_path) + 1:] if path.startswith(root_path + ".") else path
        for k, v in aliases.items(): rel = rel.replace(k, v)
        return rel or path
    nodes = {n["path"]: n for n in walk(hier["tree"])}
    if root_path not in nodes: raise SystemExit(f"root {root_path} not in hierarchy")
    tapped = [n for n in walk(nodes[root_path]) if n["base"] in tap]
    def nearest_tapped_children(n):
        out = []
        for c in n["children"]:
            if c["base"] in tap: out.append(c)
            else: out += nearest_tapped_children(c)
        return out
    entries = []
    for n in tapped:
        kids = [mk_id(c["path"]) for c in nearest_tapped_children(n)]
        role = "parent" if n["base"] in parents else ("absorb" if n["base"] in absorb else "loop")
        e = {"id": mk_id(n["path"]), "instance_path": n["path"], "module": n["module"], "role": role, "absorb_children_by_default": not kids,
             "ports": n["ports"]["inputs"] + n["ports"]["outputs"], "io_bits": None, "in_bits": None, "out_bits": None, "children": kids}
        if specs_dir is not None:
            sp = Path(specs_dir) / f"{n['module']}.ports.json"
            if sp.exists():
                s = json.loads(sp.read_text()); e["in_bits"] = s["in_bits"]; e["out_bits"] = s["out_bits"]; e["io_bits"] = s["in_bits"] + s["out_bits"]
                e["ports"] = len(s["inputs"]) + len(s["outputs"]) + 1          # + clock (the spec drops it; the manifest counted it)
        entries.append(e)
    h = rules.get("harness")
    if h:
        root = entries[0]
        entries.append({"id": h["id"], "instance_path": hier["top"], "module": h["module"], "role": "harness", "absorb_children_by_default": True,
                        "ports": root["ports"], "io_bits": root["io_bits"], "in_bits": root["out_bits"], "out_bits": root["in_bits"], "children": [],
                        "trace_module": root["id"], "ports_spec": root["module"]})
    return {"rtl_config": config, "source": f"generated-src of {config} (pipeline stage 1); module names as firtool emits them", "hierarchy_root": "TOP (TestHarness) . chiptop0 (ChipTop) . system (DigitalTop)",
            "rules_version": rules.get("version", 1), "rules": ["Derived by pipeline/manifest.py from pipeline/rules_boom.yaml; do not hand-edit.",
            "A loop boundary is always an elaborated Chisel module instance listed here.", "role=loop: own CHIA loop and DB. role=parent: integration-only (composite glue). role=absorb: modelled inside its parent.",
            "absorb_children_by_default=true: the loop agent models everything below this instance unless it chooses to delegate.", "Never invent a seam that is not an instance here.",
            "role=harness: pseudo-module for the test harness; its trace is trace_module's trace with swapped roles (gen_ports --swap)."], "modules": entries}

KEYS = ("id", "instance_path", "module", "role", "absorb_children_by_default", "children", "trace_module", "ports_spec")   # structural
INFO = ("ports", "in_bits", "out_bits", "io_bits")                                                                            # informational (counting convention: spec = without clock)
def compare(new: dict, old: dict, info: list | None = None) -> list[str]:
    diffs = []; o = {e["id"]: e for e in old["modules"]}; n = {e["id"]: e for e in new["modules"]}
    if info is not None:
        for mid in sorted(set(n) & set(o)):
            for k in INFO:
                if n[mid].get(k) is not None and o[mid].get(k) is not None and n[mid][k] != o[mid][k]: info.append(f"{mid}.{k}: {n[mid][k]} vs {o[mid][k]}")
    for mid in sorted(set(o) - set(n)): diffs.append(f"missing in derived: {mid}")
    for mid in sorted(set(n) - set(o)): diffs.append(f"extra in derived: {mid}")
    for mid in sorted(set(n) & set(o)):
        for k in KEYS:
            a, b = n[mid].get(k), o[mid].get(k)
            if a is None and b is None: continue
            if a != b: diffs.append(f"{mid}.{k}: derived {a!r} vs existing {b!r}")
    if [e["id"] for e in new["modules"]] != [e["id"] for e in old["modules"]]: diffs.append("entry order differs")
    return diffs

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("hierarchy"); ap.add_argument("rules"); ap.add_argument("--config", required=True); ap.add_argument("-o", "--out")
    ap.add_argument("--specs"); ap.add_argument("--compare")
    a = ap.parse_args()
    man = derive(json.load(open(a.hierarchy)), yaml.safe_load(open(a.rules)), a.config, Path(a.specs) if a.specs else None)
    if a.out: Path(a.out).write_text(yaml.safe_dump(man, sort_keys=False, width=200))
    print(f"{len(man['modules'])} modules: {sum(1 for e in man['modules'] if e['role']=='loop')} loop, {sum(1 for e in man['modules'] if e['role']=='parent')} parent, {sum(1 for e in man['modules'] if e['role']=='absorb')} absorb, 1 harness")
    if a.compare:
        info = []; d = compare(man, yaml.safe_load(open(a.compare)), info)
        print("REGRESSION OK: structurally identical to " + a.compare if not d else "REGRESSION DIFFERENCES:\n  " + "\n  ".join(d))
        if info: print(f"  ({len(info)} informational count differences, e.g. {info[0]}; the hand manifest counted the clock in in_bits)")
        return 0 if not d else 1

if __name__ == "__main__": sys.exit(main() or 0)
