#!/usr/bin/env python3
"""Re-implementation of chisel3 QMCMinimizer (default-to-dontcare path) to recover
the exact minimized system-instruction decode used by rocket's CSRFile."""
import itertools

class Imp:
    __slots__ = ('v', 'm', 'prime')
    def __init__(s, v, m): s.v = v; s.m = m; s.prime = True
    def __eq__(s, o): return s.v == o.v and s.m == o.m
    def __hash__(s): return hash((s.v, s.m))
    def intersects(s, y): return ((s.v ^ y.v) & s.m & y.m) == 0
    def similar(s, y):
        d = s.v - y.v
        return s.m == y.m and s.v > y.v and (d & (d - 1)) == 0
    def merge(s, y):
        s.prime = False; y.prime = False
        b = s.v - y.v
        return Imp(s.v - b, s.m - b)
    def covers(s, y): return ((s.v ^ y.v) & s.m | ~y.m & s.m) == 0
    def lt(s, y): return s.v < y.v or (s.v == y.v and s.m > y.m)

def bc(x): return bin(x).count('1')

def essential(primes, minterms):
    pc = [[t for t in minterms if p.covers(t)] for p in primes]
    for i, (ic, pi) in enumerate(zip(pc, primes)):
        for (jc, pj) in list(zip(pc, primes))[i + 1:]:
            if len(ic) > len(jc) and all(pi.covers(t) for t in jc):
                return essential([p for p in primes if p != pj], minterms)
    ess_cov = [t for t in minterms if sum(1 for p in primes if p.covers(t)) == 1]
    ess = [p for p in primes if any(p.covers(t) for t in ess_cov)]
    non = [p for p in primes if p not in ess]
    unc = [t for t in minterms if not any(p.covers(t) for p in ess)]
    if not ess or not unc: return ess, non, unc
    a, b, c = essential(non, unc)
    return ess + a, b, c

def get_cover(imps, minterms):
    if not minterms: return []
    cover = [[i for i in imps if i.covers(m)] for m in minterms]
    allc = [frozenset([x]) for x in cover[0]]
    for c1 in cover[1:]:
        allc = [a | {x} for a in allc for x in c1]
    def cost(c): return sum(bc(i.m) for i in c)
    import functools
    def key(c):
        return (cost(c),)
    best = None
    for c in allc:
        if best is None or cost(c) < cost(best): best = c
    return list(best)

def minimize_col(n, mint, maxt):
    imps = [Imp(v, m) for v, m in mint]
    maxi = [Imp(v, m) for v, m in maxt]
    full = (1 << n) - 1
    cols = [[x for x in imps if bc(x.m) == n - i] for i in range(n + 1)]
    T = [[set(x for x in c if bc(x.v) == j) for j in range(n + 1)] for c in cols]
    T.append([set() for _ in range(n + 1)])
    for i in range(n + 1):
        for j in range(n - i):
            for a in list(T[i][j]):
                for b in [b for b in T[i][j + 1] if b.similar(a)]:
                    T[i + 1][j].add(b.merge(a))
        for j in range(n - i):
            for a in [a for a in T[i][j] if a.prime]:
                if (a.m >> i) & 1 and not (a.v >> i) & 1:
                    t = Imp(a.v | (1 << i), a.m)
                    if not any(x.intersects(t) for x in maxi):
                        T[i + 1][j].add(t.merge(a))
            for a in [a for a in T[i][j + 1] if a.prime]:
                if (a.m >> i) & 1 and (a.v >> i) & 1:
                    t = Imp(a.v & ~(1 << i), a.m)
                    if not any(x.intersects(t) for x in maxi):
                        T[i + 1][j].add(a.merge(t))
    primes = [x for row in T for s in row for x in s if x.prime]
    import functools
    primes.sort(key=functools.cmp_to_key(lambda a, b: -1 if a.lt(b) else 1))
    e, ne, unc = essential(primes, imps)
    return e + get_cover(ne, unc)

def bp(s):
    s = s.replace('_', '')
    v = m = 0
    for ch in s:
        v <<= 1; m <<= 1
        if ch != '?': m |= 1
        if ch == '1': v |= 1
    return v, m

def ins(x): return (x, 0xffffffff)
TABLE = [  # inst pattern, outputs [call, break, ret, cease, wfi, sfence]
    (ins(0x00000073), [1, 0, 0, 0, 0, 0]),
    (ins(0x00100073), [0, 1, 0, 0, 0, 0]),
    (ins(0x30200073), [0, 0, 1, 0, 0, 0]),
    (ins(0x30500073), [0, 0, 0, 1, 0, 0]),
    (ins(0x10500073), [0, 0, 0, 0, 1, 0]),
    (ins(0x7b200073), [0, 0, 1, 0, 0, 0]),
    (ins(0x10200073), [0, 0, 1, 0, 0, 0]),
    (bp('0001001??????????000000001110011'), [0, 0, 0, 0, 0, 1]),
]
NAMES = ['call', 'break', 'ret', 'cease', 'wfi', 'sfence']
if __name__ == '__main__':
    for k, nm in enumerate(NAMES):
        mint = [p for p, o in TABLE if o[k]]
        maxt = [p for p, o in TABLE if not o[k]]
        cubes = minimize_col(32, mint, maxt)
        print(nm, ' | '.join('(i & 0x%08x) == 0x%08x' % (c.m, c.v) for c in cubes))
