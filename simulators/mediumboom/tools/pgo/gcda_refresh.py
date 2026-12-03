#!/usr/bin/env python3
"""Refresh the stale records of the shipped gcc profile (iteration 61).
usage: gcda_refresh.py SHIPPED FRESH OUT
gcc drops the record of every function whose control-flow checksum differs from the profile's, so the functions changed since
the shipped profile was recorded run without a profile.  This keeps the shipped record of every function whose cfg checksum
still matches the fresh profile of the current sources and takes the fresh record otherwise (changed or new functions);
records of functions absent from the fresh profile are kept as they are.  Same gcda layout as gcda_hybrid.py."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gcda_hybrid import parse, groups, write
def main():
    shipped, fresh, out = sys.argv[1:4]
    hdr, srecs, stail = parse(shipped); spre, sgroups = groups(srecs)
    _, frecs, _ = parse(fresh); _, fgroups = groups(frecs)
    fresh_by_id = {k[0]: (k, r) for k, r in fgroups}
    recs = list(spre); kept = replaced = added = 0; seen = set()
    for k, r in sgroups:
        f = fresh_by_id.get(k[0]); seen.add(k[0])
        if f is not None and f[0][2] != k[2]: recs += f[1]; replaced += 1
        else: recs += r; kept += 1
    for k, r in fgroups:
        if k[0] not in seen: recs += r; added += 1
    write(out, hdr, recs, stail)
    print('kept %d shipped records, replaced %d stale ones, added %d new functions -> %s' % (kept, replaced, added, out))
if __name__ == '__main__': main()
