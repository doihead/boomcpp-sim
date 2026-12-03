"""Reference Counter model -> golden .bct trace (synthetic self-test)."""
import sys, random
import os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'harness'))
import bct
N = int(sys.argv[2]) if len(sys.argv) > 2 else 200000
random.seed(1)
W = [1, 1, 1, 8, 100, 8, 1, 100]; TOT = sum(W); RB = (TOT + 7) // 8
w = bct.Writer(sys.argv[1], RB, frame_cycles=65536)
count = 0; wide_reg = 0
for c in range(N):
    reset = 1 if c < 5 else 0
    en = random.random() < 0.7; load = random.random() < 0.02; din = random.randrange(256); wide_in = random.getrandbits(100)
    # combinational outputs this cycle
    wrap = 1 if (count == 255 and en) else 0
    wide_out = (wide_in ^ wide_reg) & ((1 << 100) - 1)
    w.append(bct.pack_bits([(reset,1),(en,1),(load,1),(din,8),(wide_in,100),(count,8),(wrap,1),(wide_out,100)], TOT))
    # next state
    if reset: count = 0; wide_reg = 0
    else:
        if load: count = din
        elif en: count = (count + 1) & 0xff
        wide_reg = wide_in
w.close(); print('wrote', N, 'cycles, record', RB, 'bytes')
