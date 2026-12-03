#!/usr/bin/env python3
"""Group a flat profile (perf report --stdio or gprof -p) by simulation mechanism.

Reads the profile text on stdin, echoes it, then appends a breakdown: how much of the sampled time is in each
mechanism and the top functions of each.  Categories are matched on symbol names used by the kernel/tree:
  latch          per-cycle state commit (…::latch(), gen_latch, latchIssue)
  change-checks  kernel bookkeeping (inputs_changed_since_eval, evaluate_if_changed, stats)
  glue           parent/composite glue, SoC, L2 and memory models (GlueGen, eval_pass, Dispatcher, DigitalTop, InclusiveCache)
  leaf-eval      leaf module evaluate()/comb()
  runtime        main, libc/mem*, ELF/HTIF, zstd
  other          everything else
usage:  <profile producer> | python3 loop/profile_categories.py
"""
import re, sys
from collections import defaultdict

RULES = [
    ("latch", re.compile(r"::latch\w*\s*[<(]|gen_latch|::commit\(")),   # latch_full/latchIssue/latchT are latch too (2026-10-11)
    ("change-checks", re.compile(r"inputs_changed_since_eval|evaluate_if_changed|print_stats|_Function_handler|snapshot\(|port_descs|kid_eval|kid_hook|kid_snapshot|phook_|chg_fn|_fn\(void\*|NodeBase|LeafNode<")),
    ("glue", re.compile(r"GlueGen|eval_pass|Dispatcher|wiring|BoomTileModel|DigitalTopModel|InclusiveCache|evalMem|m_TOP_chiptop0_system|m_coh_wrapper_l2|\btl::|TLModel")),
    ("leaf-eval", re.compile(r"::evaluate|::eval_partial|::comb\(|::eval\(|::eval_\w+\(|Model::|^m_tile_")),
    ("runtime", re.compile(r"^main$|\bmain\b|frame_dummy|memcpy|memmove|memcmp|memset|ZSTD|zstd|elf|htif|HTIF|__libc|_int_malloc|malloc|free\b")),
]
PERF = re.compile(r"^\s*([0-9.]+)%\s+\S+\s+\S+\s+\[[.k]\]\s+(.*\S)\s*$")
GPROF = re.compile(r"^\s*([0-9.]+)\s+[0-9.]+\s+([0-9.]+)\s+(?:\d+\s+[0-9.]+\s+[0-9.]+\s+)?(\S.*\S)\s*$")

def classify(name: str) -> str:
    for cat, rx in RULES:
        if rx.search(name): return cat
    return "other"

def parse(lines):
    rows = []
    for l in lines:
        m = PERF.match(l)
        if m: rows.append((float(m.group(1)), m.group(2))); continue
        m = GPROF.match(l)
        if m and not l.lstrip().startswith(("%", "time", "Each", "Flat")):
            try: rows.append((float(m.group(1)), m.group(3)))
            except ValueError: pass
    return rows

def breakdown(text: str, top: int = 3) -> str:
    rows = parse(text.splitlines())
    if not rows: return "(profile categories: no parsable rows)"
    cats = defaultdict(list)
    for pct, name in rows: cats[classify(name)].append((pct, name))
    total = sum(p for p, _ in rows)
    out = [f"== profile by mechanism ({total:.0f}% of samples listed above; the rest is below the percent cut-off)"]
    order = ["latch", "change-checks", "glue", "leaf-eval", "runtime", "other"]
    for c in sorted(cats, key=lambda c: -sum(p for p, _ in cats[c])):
        s = sum(p for p, _ in cats[c]); n = len(cats[c])
        out.append(f"  {c:14s} {s:5.1f}%  ({n} functions)")
        for pct, name in sorted(cats[c], reverse=True)[:top]:
            out.append(f"      {pct:5.1f}%  {name[:110]}")
    return "\n".join(out)

if __name__ == "__main__":
    text = sys.stdin.read()
    sys.stdout.write(text if text.endswith("\n") or not text else text + "\n")
    print(breakdown(text))
