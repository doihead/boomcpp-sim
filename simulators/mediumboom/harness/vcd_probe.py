#!/usr/bin/env python3
"""Tiny VCD probe: print selected signals per clock cycle (sampled just before
each posedge of the given clock, i.e. the values registers capture).
  vcd_probe.py dump.vcd --clock TestDriver.clock --sig <regex> [--from C --to C]"""
import re, sys, argparse
ap = argparse.ArgumentParser(); ap.add_argument('vcd'); ap.add_argument('--clock', default='clock'); ap.add_argument('--sig', required=True)
ap.add_argument('--from', dest='c0', type=int, default=0); ap.add_argument('--to', type=int, default=10**9); a = ap.parse_args()
pat = re.compile(a.sig); scope = []; code2name = {}; clock_code = None
f = open(a.vcd, errors='replace')
for line in f:
    t = line.split()
    if not t: continue
    if t[0] == '$scope': scope.append(t[2])
    elif t[0] == '$upscope': scope.pop()
    elif t[0] == '$var':
        full = '.'.join(scope + [t[4]]); code = t[3]
        if full.endswith(a.clock) and clock_code is None: clock_code = code
        if pat.search(full): code2name.setdefault(code, full)
    elif t[0] == '$enddefinitions': break
print('# clock', clock_code, '| signals:', len(code2name), file=sys.stderr)
vals = {c: None for c in code2name}; clk = None; cycle = 0
for line in f:
    line = line.rstrip('\n')
    if not line or line[0] in '#$': continue
    if line[0] in 'b':
        v, code = line[1:].split(' ', 1) if ' ' in line else (line[1:], '')
    else:
        v, code = line[0], line[1:]
    if code == clock_code:
        nv = int(v, 2) if v not in 'xz' else 0
        if clk == 0 and nv == 1:   # posedge: report values captured
            if a.c0 <= cycle < a.to:
                items = [f"{code2name[c].split('.')[-1]}={int(vals[c],2) if vals[c] and 'x' not in vals[c] else vals[c]:#x}" if vals[c] and 'x' not in vals[c] else f"{code2name[c].split('.')[-1]}={vals[c]}" for c in code2name if vals[c] not in (None, '0', '0'*len(vals[c] or ''))]
                print(f"[{cycle}] " + '  '.join(items))
            cycle += 1
        clk = nv
    elif code in vals: vals[code] = v
