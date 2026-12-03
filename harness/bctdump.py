#!/usr/bin/env python3
"""Print port values of a .bct trace for a cycle range.
  bctdump.py <trace.bct> <ports.json|ports.txt> [--from C] [--to C] [--nonzero] [--ports regex]"""
import sys, os, re, json, argparse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bct
ap = argparse.ArgumentParser(); ap.add_argument('trace'); ap.add_argument('spec')
ap.add_argument('--from', dest='c0', type=int, default=0); ap.add_argument('--to', type=int, default=None)
ap.add_argument('--nonzero', action='store_true'); ap.add_argument('--ports', default=None)
a = ap.parse_args()
if a.spec.endswith('.json'):
    s = json.load(open(a.spec)); ports = [(p['name'], p['width'], 'in') for p in s['inputs']] + [(p['name'], p['width'], 'out') for p in s['outputs']]
else:
    ports = [(l.split()[1], int(l.split()[2]), l.split()[0]) for l in open(a.spec) if l.strip()]
r = bct.Reader(a.trace); widths = [w for _, w, _ in ports]
assert (sum(widths) + 7) // 8 == r.rb, f"record bytes {r.rb} != spec {(sum(widths)+7)//8}"
pat = re.compile(a.ports) if a.ports else None
end = min(r.n, a.to if a.to is not None else a.c0 + 8)
print(f"# {a.trace}: {r.n} cycles, {r.rb} B/record")
for c in range(a.c0, end):
    vals = bct.unpack_bits(r.record(c), widths)
    items = [f"{d[:1]}:{n}={v:#x}" for (n, w, d), v in zip(ports, vals) if (v or not a.nonzero) and (not pat or pat.search(n))]
    print(f"[{c}] " + "  ".join(items))
