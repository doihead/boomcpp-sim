#!/usr/bin/env python3
"""Print the order of the predict_target / predict_branch DPI calls in a Verilator build of the SwBPD
BranchPredictor as SWBPD_BTB_ORDER / SWBPD_PRED_ORDER initializers ({{bank, lane}, ...}).  The (bank, lane) of a call is
read from its pc argument (banked_predictors_<bank>, + 2 * lane).  All calls must sit in one function, in the order
the clock edge makes them."""
import re, sys, glob
calls, funcs = {'predict_target': [], 'predict_branch': []}, set()
for path in sorted(glob.glob(sys.argv[1] + '/*.cpp')):
    src = open(path).read()
    fn = None
    for m in re.finditer(r'^\S.*\bvoid (\w+)\(.*\{$|Vdpiimwrap_(predict_target|predict_branch)_TOP\w*\(([^;]*);', src, re.M):
        if m.group(1): fn = m.group(1); continue
        if src[m.start() - 5:m.start()].endswith('void '): continue   # the wrapper's own definition
        args = m.group(3)
        bank = re.search(r'banked_predictors_(\d)', args)
        if not bank: continue
        off = re.search(r'\(\s*(\d)ULL\s*\+', args)
        calls[m.group(2)].append((int(bank.group(1)), int(off.group(1)) // 2 if off else 0))
        funcs.add((path, fn))
assert len(funcs) == 1, f'DPI calls spread over several functions, order not determined here: {funcs}'
for k, v in calls.items():
    assert sorted(v) == [(b, w) for b in range(2) for w in range(4)], (k, v)
fmt = lambda v: '{' + ','.join('{%d,%d}' % x for x in v) + '}'
print(fmt(calls['predict_target']), fmt(calls['predict_branch']))
