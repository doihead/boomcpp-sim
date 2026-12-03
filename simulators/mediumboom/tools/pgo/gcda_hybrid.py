#!/usr/bin/env python3
"""Carry the shipped gcc profile over a code change (iteration 51).
usage: gcda_hybrid.py SHIPPED NEW_FRESH PARENT_FRESH OUT

The shipped profile (tools/pgo/run_soc.profile) has measured faster than a freshly recorded one in every turn that tried
(this turn: the parent sources with a fresh profile are 1.5-2.5% slower than with the shipped one), so it is kept as it is
for every function this turn did not change.  gcc drops the profile of a function whose control-flow checksum differs
from the record, so the functions this turn changed or added (their cfg checksum differs between the fresh profiles of the
parent sources and of the new sources, or they are absent from the parent's) take their records from the fresh profile of
the new sources; the shipped records of those functions (if any) are replaced.  Functions are identified by gcc's profile
id (a hash of the mangled name).  To use after changing a source: `make pgo-train` on the new sources (fresh profile), the
same on the parent sources (parent fresh), then this script, and ship OUT as tools/pgo/run_soc.profile.
gcda layout (gcc 11): 12-byte header, then records of 4-byte tag, 4-byte signed length (in 4-byte words) and data; a
function record (tag 0x01000000: ident, lineno_checksum, cfg_checksum) is followed by its counter records until the next
one; a negative length marks a counter record whose counters are all zero (no data follows); a zero word ends the file."""
import struct, sys

def parse(path):
    b = open(path, 'rb').read(); hdr = b[:12]; recs = []; i = 12
    while i + 8 <= len(b):
        tag, n = struct.unpack_from('<Ii', b, i); nb = 4 * n if n > 0 else 0
        data = b[i + 8:i + 8 + nb]; recs.append((tag, n, data)); i += 8 + nb
    tail = b[i:]; assert len(tail) <= 4, path   # a 4-byte zero end marker
    return hdr, recs, tail

def groups(recs):   # -> (pre-function records, [(key, [records])]); key = (ident, lineno_checksum, cfg_checksum)
    pre, out, cur = [], [], None
    for tag, n, data in recs:
        if tag == 0x01000000:
            cur = (struct.unpack('<III', data), [(tag, n, data)]); out.append(cur)
        elif cur is None: pre.append((tag, n, data))
        else: cur[1].append((tag, n, data))
    return pre, out

def write(path, hdr, recs, tail):
    with open(path, 'wb') as f:
        f.write(hdr)
        for tag, n, data in recs: f.write(struct.pack('<Ii', tag, n)); f.write(data)
        f.write(tail)

def main():
    shipped, new_fresh, parent_fresh, out = sys.argv[1:5]
    hdr, recs, tail = parse(shipped); pre, sg = groups(recs)
    ng = groups(parse(new_fresh)[1])[1]
    pf = {k[0]: k for k, _ in groups(parse(parent_fresh)[1])[1]}
    changed = {k[0]: rs for k, rs in ng if not (k[0] in pf and pf[k[0]][2] == k[2])}   # cfg checksum differs or new
    kept, replaced = [], 0
    for k, rs in sg:
        if k[0] in changed: kept.extend(changed.pop(k[0])); replaced += 1
        else: kept.extend(rs)
    added = len(changed)
    for rs in changed.values(): kept.extend(rs)
    write(out, hdr, pre + kept, tail)
    print('shipped functions %d: %d replaced by fresh records, %d fresh functions added' % (len(sg), replaced, added))

if __name__ == '__main__':
    if len(sys.argv) == 3:   # identity test: gcda_hybrid.py IN OUT
        hdr, recs, tail = parse(sys.argv[1]); write(sys.argv[2], hdr, recs, tail); print('rewritten')
    else: main()
