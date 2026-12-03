#!/usr/bin/env python3
"""Extract a module's port spec (inputs, outputs, widths) and port-to-port
combinational dependencies (comb_deps) from firtool-generated Verilog.

Usage: portspec.py <gen-collateral dir> <ModuleName> [-o ports.json]

comb_deps[output] = sorted list of input ports that reach `output` through
`assign`/`wire` logic only (no register crossing).  Registers are detected
as identifiers assigned inside `always @(posedge clock)` blocks; anything
assigned there (or driven by a submodule instance output, or a memory read
port) breaks the combinational chain.  Submodule instance outputs are
treated as registers (conservative: a combinational path through a child
module is missed).  Good enough for the kernel's evaluation order on BOOM
modules, where cross-module same-cycle paths are via top-level assigns.
"""
import re, sys, json, os, argparse

IDENT = r'[A-Za-z_][\w$]*'
port_re = re.compile(r'^\s*(input|output)\s+(?:(?:wire|reg|logic)\s+)?(?:\[(\d+):(\d+)\]\s+)?(' + IDENT + ')', re.M)
assign_re = re.compile(r'^\s*assign\s+(' + IDENT + r')\s*(?:\[[^\]]*\])?\s*=\s*(.*?);', re.M | re.S)
wire_re = re.compile(r'^\s*wire\s+(?:\[[^\]]*\]\s+)?(' + IDENT + r')\s*=\s*(.*?);', re.M | re.S)
always_re = re.compile(r'always\s*@\(posedge\s+clock\)(.*?)(?=^\s*always\b|^\s*assign\b|^\s*endmodule)', re.M | re.S)
nb_assign_re = re.compile(r'(' + IDENT + r')\s*(?:\[[^\]]*\])?\s*<=')
inst_re = re.compile(r'^\s+(' + IDENT + r')\s+(' + IDENT + r')\s*\((.*?)^\s*\);', re.M | re.S)
conn_re = re.compile(r'\.(' + IDENT + r')\s*\(\s*(.*?)\s*\)\s*(?:,|$)', re.M | re.S)
kw = set('posedge negedge if else begin end case endcase default assign wire reg logic input output'.split())

def idents(expr):
    expr = re.sub(r"\d+'[hbdo][0-9a-fA-F_xXzZ]+", ' ', expr)
    expr = re.sub(r'//.*', ' ', expr)
    return {i for i in re.findall(IDENT, expr) if i not in kw and not i[0].isdigit()}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('gen_dir'); ap.add_argument('module'); ap.add_argument('-o', '--out')
    a = ap.parse_args()
    txt = open(os.path.join(a.gen_dir, a.module + '.sv'), errors='ignore').read()
    hdr, body = txt.split(');', 1)
    inputs, outputs = [], []
    for d, hi, lo, name in port_re.findall(hdr):
        w = (int(hi) - int(lo) + 1) if hi else 1
        (inputs if d == 'input' else outputs).append({'name': name, 'width': w})
    inset = {p['name'] for p in inputs} - {'clock'}
    # combinational driver graph: sink -> set(sources)
    drivers = {}
    for lhs, rhs in assign_re.findall(body) + wire_re.findall(body):
        drivers.setdefault(lhs, set()).update(idents(rhs))
    # firtool declares every register and memory with `reg`; that is exact.
    regs = set(re.findall(r'^\s*reg\s+(?:\[[^\]]*\]\s+)?(' + IDENT + r')', body, re.M))
    # also catch `always @(posedge clock)` non-blocking targets (belt and braces),
    # but only statements of the form `<ident> <= ...;` at statement start.
    for blk in always_re.findall(body + '\nendmodule'):
        regs.update(re.findall(r'^\s*(' + IDENT + r')\s*(?:\[[^\]]*\])?\s*<=', blk, re.M))
    # instance outputs = registers (conservative); instance inputs irrelevant
    for mod, inst, conns in inst_re.findall(body):
        for port, expr in conn_re.findall(conns):
            if re.match(r'^(io_)?.*', port):
                # we cannot tell direction without the child; treat every
                # connected plain identifier as potentially instance-driven
                # only if it has no other driver in this module
                for i in idents(expr):
                    if i not in drivers and i not in inset:
                        regs.add(i)
    comb = {}
    for o in outputs:
        seen, stack, deps = set(), [o['name']], set()
        while stack:
            s = stack.pop()
            if s in seen: continue
            seen.add(s)
            if s in inset: deps.add(s); continue
            if s in regs and s != o['name']: continue
            for src in drivers.get(s, ()):
                stack.append(src)
        comb[o['name']] = sorted(deps)
    spec = {'module': a.module, 'clock': 'clock', 'reset': 'reset',
            'inputs': [p for p in inputs if p['name'] != 'clock'],
            'outputs': outputs, 'comb_deps': {k: v for k, v in comb.items() if v},
            'in_bits': sum(p['width'] for p in inputs if p['name'] != 'clock'),
            'out_bits': sum(p['width'] for p in outputs), 'n_regs_detected': len(regs)}
    js = json.dumps(spec, indent=1)
    if a.out: open(a.out, 'w').write(js)
    else: print(js)
    print(f"{a.module}: {len(spec['inputs'])} inputs ({spec['in_bits']} b), {len(outputs)} outputs ({spec['out_bits']} b), "
          f"{sum(1 for v in comb.values() if v)} outputs with comb deps, {len(regs)} regs", file=sys.stderr)
main()
