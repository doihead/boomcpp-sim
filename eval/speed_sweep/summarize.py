#!/usr/bin/env python3
"""Summarize run_sweep.py results: per file, the mean over programs of core cycles / wall second (the speed loop's
metric), for all programs and per split, plus how many runs were ok (exact RTL cycle count, exit 0).

  summarize.py mega_boomcpp.jsonl mega_v1.jsonl mega_v4.jsonl
  summarize.py --csv data/sweep_programs.csv       # the paper's sweep (per-program rows for both configurations)
"""
import argparse, csv, json
from collections import defaultdict


def stats(rows):
    ok = [r for r in rows if r["ok"]]
    return len(ok), len(rows), (sum(r["cyc_s"] for r in ok) / len(ok) if ok else 0.0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="*"); ap.add_argument("--csv")
    a = ap.parse_args()
    groups = defaultdict(list)
    for f in a.files:
        for line in open(f):
            groups[f].append(json.loads(line))
    if a.csv:
        for r in csv.DictReader(open(a.csv)):
            groups[f"{r['config']}: {r['simulator']}"].append({"split": r["split"], "ok": r["ok"] == "1", "cyc_s": float(r["cyc_s"])})
    print(f"{'results':44} {'all':>20} {'train':>20} {'holdout':>20}   mean cyc/s [ok/n]")
    for name, rows in groups.items():
        cols = [stats(rows)] + [stats([r for r in rows if r.get("split") == s]) for s in ("train", "holdout")]
        print(f"{name[:44]:44} " + " ".join(f"{m:>11,.0f} [{k:>3}/{n:>3}]" for k, n, m in cols))


if __name__ == "__main__":
    main()
