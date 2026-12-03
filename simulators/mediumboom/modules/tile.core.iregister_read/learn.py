#!/usr/bin/env python3
# Learns per-lane uopc -> RRd decode rows (br op1 op2 imm fn dw csr) from the golden traces:
# the registered exe_reqs outputs of a valid lane carry the decoder output of that uop.
# usage: learn.py [max_cycles_per_trace] < trace list ; writes learned_tab.txt
import sys, os, json, struct, collections
import numpy as np, zstandard
D = os.path.dirname(os.path.abspath(__file__))
spec = json.load(open(os.path.join(D, '../../traces/specs/RegisterRead_1.ports.json')))
off = {}; o = 0
for p in spec['inputs'] + spec['outputs']: off[p['name']] = (o, p['width']); o += p['width']
NL = sum(1 for p in spec['inputs'] if p['name'].startswith('io_iss_valids_'))
F = ['ctrl_br_type','ctrl_op1_sel','ctrl_op2_sel','ctrl_imm_sel','ctrl_op_fcn','ctrl_fcn_dw','ctrl_csr_cmd']
HDR = struct.Struct('<4sIQIIQQ')
maxc = int(sys.argv[1]) if len(sys.argv) > 1 else 1 << 62
def field(a, name):
    if name not in off: return None
    o, w = off[name]; v = np.zeros(a.shape[0], np.uint64)
    for b in range(w):
        bit = o + b
        v |= ((a[:, bit >> 3] >> (bit & 7)) & 1).astype(np.uint64) << np.uint64(b)
    return v
seen = [collections.Counter() for _ in range(NL)]
for path in sys.stdin.read().split():
    f = open(path, 'rb'); magic, rb, n, fc, nf, idx, _ = HDR.unpack(f.read(HDR.size))
    f.seek(idx); index = [struct.unpack('<QQ', f.read(16)) for _ in range(nf)]
    dz = zstandard.ZstdDecompressor(); done = 0
    for fi, (fo, sz) in enumerate(index):
        if done >= maxc: break
        cyc = n - fi * fc if fi + 1 == nf else fc
        f.seek(fo); a = np.frombuffer(dz.decompress(f.read(sz), max_output_size=cyc * rb), np.uint8).reshape(cyc, rb)
        a = np.bitwise_xor.accumulate(a, axis=0); done += cyc
        for l in range(NL):
            pre = f'io_exe_reqs_{l}_'
            v = field(a, pre + 'valid').astype(bool)
            cols = [field(a, pre + 'bits_uop_uopc')] + [field(a, pre + 'bits_uop_' + x) for x in F] + [field(a, pre + 'bits_uop_prs1')]
            cols = [c if c is not None else np.zeros(cyc, np.uint64) for c in cols]
            m = np.stack(cols, 1)
            killed = (m[:, :8] == 0).all(1)   # a killed lane is all zero (+ dst_rtype RT_X)
            m = m[v | ~killed]
            u, c = np.unique(m, axis=0, return_counts=True)
            for r, k in zip(u, c): seen[l][tuple(int(x) for x in r)] += int(k)
    print(path, file=sys.stderr)
rows = {}
for l in range(NL):
    for r, k in seen[l].items():
        u, br, op1, op2, imm, fn, dw, csr, prs1 = r
        if csr == 2 and prs1 == 0: csr = -1   # csr_ren may have rewritten S/C to R: unknown
        key = (l, u, br, op1, op2, imm, fn, dw); rows.setdefault(key, collections.Counter())[csr] += k
with open(os.path.join(D, 'learned_tab.txt'), 'w') as out:
    for key in sorted(rows):
        l, u, br, op1, op2, imm, fn, dw = key; cs = rows[key]
        csr = max((c for c in cs if c >= 0), default=-1, key=lambda c: cs[c])
        out.write(f'lane {l} uopc {u:3d} : br {br} op1 {op1} op2 {op2} imm {imm} fn {fn:2d} dw {dw} csr {csr}  ({sum(cs.values())}) {dict(cs)}\n')
