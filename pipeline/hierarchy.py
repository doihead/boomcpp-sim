#!/usr/bin/env python3
"""Instance hierarchy of an elaborated Chipyard design from its gen-collateral Verilog.

firtool emits one <Module>.sv per module and instantiations as `  <Module> <inst> (` lines, so the tree is
recoverable without FIRRTL annotations.  Nodes: {"path": "TOP.chiptop0.system...", "module": "BoomCore",
"base": "BoomCore", "ports": {"inputs": n, "outputs": n}, "children": [...]}.  `base` strips firtool's
uniquification suffix (ALUExeUnit_1 -> ALUExeUnit) so rules can speak in Chisel class names.

  python -m pipeline.hierarchy <gen-collateral dir> [--root TestHarness] [--top TOP] -o hierarchy.json
"""
from __future__ import annotations
import argparse, json, re, sys
from pathlib import Path

INST_RE = re.compile(r"^\s+([A-Za-z_][\w$]*)\s+([A-Za-z_][\w$]*)\s*\(\s*(?://.*)?$", re.M)
PARAM_INST_RE = re.compile(r"^\s+([A-Za-z_][\w$]*)\s+#\(", re.M)       # parameterised instantiation: `Mod #(` ... `) inst (`
PORT_RE = re.compile(r"^\s*(input|output)\s+(?:(?:wire|reg|logic)\s+)?(?:\[\d+:\d+\]\s+)?([A-Za-z_][\w$]*)", re.M)
KEYWORDS = {"if", "else", "assign", "always", "always_ff", "always_comb", "module", "wire", "reg", "logic", "initial", "case", "casez", "for", "begin", "end", "function", "task", "generate", "endmodule", "input", "output", "inout", "parameter", "localparam", "integer", "automatic", "return", "while", "typedef", "import"}

def base_name(module: str) -> str:
    return re.sub(r"_\d+$", "", module)

def parse_module(sv: Path) -> dict:
    txt = sv.read_text(errors="ignore")
    hdr, _, body = txt.partition("\n);\n")
    ports = PORT_RE.findall(hdr)
    insts = []
    for m in INST_RE.finditer(body):
        mod, inst = m.group(1), m.group(2)
        if mod in KEYWORDS or inst in KEYWORDS: continue
        insts.append((mod, inst))
    # parameterised instantiations: `SimTMACounterDump #(` ... `) name (`
    for m in PARAM_INST_RE.finditer(body):
        tail = body[m.end():m.end() + 4000]; mm = re.search(r"\)\s*([A-Za-z_][\w$]*)\s*\(", tail)
        if mm: insts.append((m.group(1), mm.group(1)))
    return {"module": sv.stem, "inputs": sum(1 for d, _ in ports if d == "input"), "outputs": sum(1 for d, _ in ports if d == "output"), "insts": insts}

def build(gen_dir: Path, root_module: str = "TestHarness", top_name: str = "TOP") -> dict:
    gen_dir = Path(gen_dir); mods = {}
    def get(mod):
        if mod not in mods:
            f = gen_dir / f"{mod}.sv"
            mods[mod] = parse_module(f) if f.exists() else {"module": mod, "inputs": 0, "outputs": 0, "insts": [], "blackbox": True}
        return mods[mod]
    def node(mod, path):
        m = get(mod)
        return {"path": path, "module": mod, "base": base_name(mod), "ports": {"inputs": m["inputs"], "outputs": m["outputs"]},
                "blackbox": m.get("blackbox", False), "children": [node(cm, f"{path}.{ci}") for cm, ci in m["insts"]]}
    tree = node(root_module, top_name)
    n = 0
    def count(t):
        nonlocal n; n += 1
        for c in t["children"]: count(c)
    count(tree)
    return {"root_module": root_module, "top": top_name, "gen_dir": str(gen_dir), "n_instances": n, "tree": tree}

def walk(tree: dict):
    yield tree
    for c in tree["children"]: yield from walk(c)

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("gen_dir"); ap.add_argument("--root", default="TestHarness"); ap.add_argument("--top", default="TOP"); ap.add_argument("-o", "--out")
    ap.add_argument("--find", help="print paths of instances whose base class matches this regex")
    a = ap.parse_args()
    h = build(Path(a.gen_dir), a.root, a.top)
    if a.out: Path(a.out).write_text(json.dumps(h, indent=1))
    print(f"{h['n_instances']} instances under {a.top} ({a.root})")
    if a.find:
        for nd in walk(h["tree"]):
            if re.search(a.find, nd["base"]): print(f"{nd['path']}  {nd['module']}  in={nd['ports']['inputs']} out={nd['ports']['outputs']}")

if __name__ == "__main__": main()
