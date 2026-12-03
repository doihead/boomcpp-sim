#!/usr/bin/env python3
"""Pipeline stage 4: port specs for every traced module of a manifest, from the generated Verilog.

Writes into <out>/:  <Module>.ports.json (one per Chisel module class, via harness/portspec.py),
<id>.ports.txt (the sampler's per-instance port list: "in|out name width", inputs then outputs) and
bct_modules.txt ("id instance_path module" for every traced instance).  Traced = role loop or parent
(absorbed modules are modelled inside their parent and have no trace).

  python -m pipeline.specs <gen-collateral dir> <modules.yaml> -o <specs dir> [--compare traces/specs]
"""
from __future__ import annotations
import argparse, json, subprocess, sys
from pathlib import Path
import yaml
HERE = Path(__file__).resolve().parent.parent

def traced(man: dict) -> list[dict]:
    return [e for e in man["modules"] if e["role"] in ("loop", "parent")]

def generate(gen_dir: Path, man: dict, out: Path, python: str = sys.executable) -> dict:
    out = Path(out); out.mkdir(parents=True, exist_ok=True); done = {}
    for e in traced(man):
        js = out / f"{e['module']}.ports.json"
        if e["module"] not in done:
            r = subprocess.run([python, str(HERE / "harness/portspec.py"), str(gen_dir), e["module"], "-o", str(js)], capture_output=True, text=True)
            if r.returncode: raise RuntimeError(f"portspec {e['module']}: {r.stderr[-500:]}")
            done[e["module"]] = json.loads(js.read_text())
        s = done[e["module"]]
        (out / f"{e['id']}.ports.txt").write_text("".join(f"in {p['name']} {p['width']}\n" for p in s["inputs"]) + "".join(f"out {p['name']} {p['width']}\n" for p in s["outputs"]))
    (out / "bct_modules.txt").write_text("".join(f"{e['id']} {e['instance_path']} {e['module']}\n" for e in traced(man)))
    return {"classes": len(done), "instances": len(traced(man))}

def compare(new: Path, old: Path) -> list[str]:
    diffs = []
    for f in sorted(Path(new).iterdir()):
        o = Path(old) / f.name
        if not o.exists(): diffs.append(f"new file {f.name}"); continue
        if f.suffix == ".json":
            a, b = json.loads(f.read_text()), json.loads(o.read_text())
            for k in ("inputs", "outputs", "comb_deps", "in_bits", "out_bits"):
                if a.get(k) != b.get(k): diffs.append(f"{f.name}: {k} differs")
        elif f.read_bytes() != o.read_bytes(): diffs.append(f"{f.name}: content differs")
    for o in sorted(Path(old).iterdir()):
        if not (Path(new) / o.name).exists(): diffs.append(f"missing {o.name}")
    return diffs

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("gen_dir"); ap.add_argument("manifest"); ap.add_argument("-o", "--out", required=True); ap.add_argument("--compare")
    a = ap.parse_args()
    r = generate(Path(a.gen_dir), yaml.safe_load(open(a.manifest)), Path(a.out))
    print(f"specs: {r['classes']} module classes, {r['instances']} traced instances -> {a.out}")
    if a.compare:
        d = compare(Path(a.out), Path(a.compare))
        print("REGRESSION OK: specs identical to " + a.compare if not d else "REGRESSION DIFFERENCES:\n  " + "\n  ".join(d)); return 0 if not d else 1

if __name__ == "__main__": sys.exit(main() or 0)
