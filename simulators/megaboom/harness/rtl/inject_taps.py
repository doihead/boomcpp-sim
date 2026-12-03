#!/usr/bin/env python3
"""Inject Verilator metacomments into the generated Verilog of the manifest
modules so the sampler can read their ports:
  * `/*verilator no_inline_module*/` keeps each tapped module a real instance
    (own scope, own port variables);
  * `/*verilator public_flat_rd*/` on every port registers it (read-only) in
    Verilator's symbol table.  Read-only avoids the public_flat_rw
    pessimization (10x slowdown measured 2026-10-06).
Idempotent (marker comment); `--undo` restores the original text exactly.
Usage: inject_taps.py <gen-collateral dir> <modules.yaml> [--undo]
"""
import re, sys, yaml
from pathlib import Path
MARK = "// BCT_TAPS_INJECTED\n"
PUB = " /*verilator public_flat_rd*/"
NOINL = "  /*verilator no_inline_module*/\n"
gen, manifest = Path(sys.argv[1]), sys.argv[2]
undo = "--undo" in sys.argv
mods = sorted({m["module"] for m in yaml.safe_load(open(manifest))["modules"] if m["role"] != "absorb"})
port_re = re.compile(r'^(\s*(?:input|output)\s+(?:(?:wire|reg|logic)\s+)?(?:\[\d+:\d+\]\s+)?)([A-Za-z_][\w$]*)(.*)$')
n = 0
for m in mods:
    f = gen / f"{m}.sv"
    if not f.exists(): print(f"[inject] missing {f}", file=sys.stderr); continue
    txt = f.read_text()
    if undo:
        if not txt.startswith(MARK): continue
        txt = txt[len(MARK):].replace(PUB, "").replace(NOINL, "", 1)
        f.write_text(txt); n += 1; continue
    if txt.startswith(MARK): continue
    hdr, body = txt.split("\n);\n", 1)           # firtool puts the port-list terminator on its own line
    out = []
    for line in hdr.split("\n"):
        mm = port_re.match(line)
        if mm and not line.lstrip().startswith("//"):
            line = f"{mm.group(1)}{mm.group(2)}{PUB}{mm.group(3)}"
        out.append(line)
    f.write_text(MARK + "\n".join(out) + "\n);\n" + NOINL + body); n += 1
print(f"[inject] {'restored' if undo else 'tagged'} {n} modules in {gen}")
