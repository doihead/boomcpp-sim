#!/usr/bin/env python3
"""Export a speed-lineage entry (default: the fastest accepted one) as a buildable source tree.

The speed loop keeps every accepted tree as a tarball inside loops/<config>/speed/loop.db (column source_blob), so the
fastest simulator is reproducible from the repository alone: this script assembles the same workspace the loop builds
(the repo's kernel/ harness/ tools/ tests/ docs/ Makefile, the configuration's modules.yaml / port specs / corpus, then
the entry's tree on top) and prints how to build and run it.  Needs only the Python standard library.

    python3 loop/export_tree.py --config mega --out /tmp/boom_mega          # fastest accepted Mega entry
    python3 loop/export_tree.py --config mega --iteration 68 --out DIR      # a specific iteration
    python3 loop/export_tree.py --config medium --out DIR                   # the Medium lineage (loops/speed/loop.db)
    python3 loop/export_tree.py --config mega --list                        # show the accepted entries

Then:  cd DIR && make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check
       ./build/run_soc --elf prog.riscv --max-cycles 50000000 [--dump-counters]
Export needs any python3 (standard library only).  Build needs g++ >= 12 (C++20), GNU make, a python3 with PyYAML (the only
third-party module the generators import; pass it as PY=), and zstd (system package, or ZSTD_DIR=$(bash harness/ensure_zstd.sh | tail -1)).
An AVX-512 host (Zen 4, Sapphire Rapids) runs the fast path; any x86-64-v3 host builds and runs the same bit-exact model via the
scalar fallback in kernel/simd512.hh.  Lockstep checking against RTL traces (build/eval_merged_check) needs the trace cache (S3).
"""
import argparse, base64, io, json, os, shutil, sqlite3, sys, tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent   # boomcpp/
REPO_PARTS = ("kernel", "harness", "tools", "tests", "docs", "Makefile", "THREADS")


def cfg_paths(config: str) -> dict:
    if config in ("", "medium", "legacy"):
        return {"manifest": HERE / "modules.yaml", "specs": HERE / "traces/specs", "corpus": HERE / "traces/corpus_v1.json",
                "modules": HERE / "modules", "db": HERE / "loops/speed/loop.db", "name": "medium"}
    d = HERE / "configs" / config
    if not d.is_dir(): sys.exit(f"no such configuration: {d}")
    return {"manifest": d / "modules.yaml", "specs": d / "specs", "corpus": d / "corpus.json", "modules": d / "modules",
            "db": HERE / "loops" / config / "speed/loop.db", "name": config}


def pick(con, entry, iteration):
    if entry: row = con.execute("SELECT * FROM entries WHERE entry_id LIKE ?", (entry + "%",)).fetchone()
    elif iteration is not None: row = con.execute("SELECT * FROM entries WHERE iteration=? ORDER BY accepted DESC, created DESC LIMIT 1", (iteration,)).fetchone()
    else: row = con.execute("SELECT * FROM entries WHERE accepted=1 ORDER BY cycles_per_second DESC, iteration DESC LIMIT 1").fetchone()
    if row is None: sys.exit("no matching entry")
    return row


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", default="mega", help="configuration name under configs/ (mega, ...) or 'medium' for the legacy lineage")
    ap.add_argument("--entry", help="entry id (prefix ok); default: the fastest accepted entry")
    ap.add_argument("--iteration", type=int, help="iteration number instead of --entry")
    ap.add_argument("--out", help="output directory (created; must not exist)")
    ap.add_argument("--list", action="store_true", help="list accepted entries and exit")
    a = ap.parse_args()
    cfg = cfg_paths(a.config)
    if not cfg["db"].exists(): sys.exit(f"no lineage DB at {cfg['db']}")
    con = sqlite3.connect(f"file:{cfg['db']}?mode=ro", uri=True); con.row_factory = sqlite3.Row
    if a.list:
        for r in con.execute("SELECT iteration, entry_id, cycles_per_second, created, substr(changes_summary,1,90) s FROM entries WHERE accepted=1 ORDER BY cycles_per_second DESC, iteration DESC"):
            print(f"iter {r['iteration']:>3}  {r['entry_id']}  {r['cycles_per_second']:>9,.0f} cyc/s  {r['created'][:16]}  {r['s'].splitlines()[0] if r['s'] else ''}")
        return
    if not a.out: sys.exit("--out DIR is required (or --list)")
    out = Path(a.out).resolve()
    if out.exists(): sys.exit(f"{out} exists; choose a new directory")
    row = pick(con, a.entry, a.iteration)
    out.mkdir(parents=True)
    # 1. the repo parts (symlinks dereferenced) and the configuration's manifest / specs / corpus at the legacy locations
    for rel in REPO_PARTS:
        src = HERE / rel
        if not src.exists(): continue
        if src.is_dir(): shutil.copytree(src, out / rel, symlinks=False, ignore=shutil.ignore_patterns("__pycache__", "*.pyc", "build"))
        else: shutil.copy(src, out / rel)
    shutil.copy(cfg["manifest"], out / "modules.yaml")
    (out / "traces").mkdir(); shutil.copytree(cfg["specs"], out / "traces/specs", symlinks=False)
    if cfg["corpus"].exists(): shutil.copy(cfg["corpus"], out / "traces/corpus_v1.json")
    # 2. the entry's tree on top (kernel/ harness/ tools/ modules/ tests/ docs/ Makefile THREADS as the loop stored them)
    blob = base64.b64decode(row["source_blob"])
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:gz") as tf: tf.extractall(out)
    score = json.loads(row["score_json"] or "{}")
    info = {"config": cfg["name"], "entry_id": row["entry_id"], "iteration": row["iteration"], "created": row["created"],
            "cycles_per_second": row["cycles_per_second"], "parent_id": row["parent_id"],
            "lockstep": score.get("g1", {}).get("matched"), "holdout": score.get("g2", {}).get("passed")}
    (out / "EXPORT.json").write_text(json.dumps(info, indent=1))
    (out / "EXPORT.md").write_text(f"""# Exported speed-lineage entry

configuration {cfg['name']}, iteration {row['iteration']}, entry {row['entry_id']}, created {row['created']}
timed mean {row['cycles_per_second']:,.0f} cyc/s on the loop's evaluation nodes; parent {row['parent_id']}

## Build
    make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check
(zstd missing? ZSTD_DIR=$(bash harness/ensure_zstd.sh | tail -1); check binary for lockstep: add check_bin)

## Run
    ./build/run_soc --elf prog.riscv --max-cycles 50000000            # standalone, HTIF console on stdout
    ./build/run_soc --elf prog.riscv --max-cycles N --dump-counters   # + the 110 TMA counters and HPM CSRs at exit
    ./build/eval_merged_check --bench-dir <trace dir> --check-all      # lockstep against an RTL trace, every module compared

## Notes of this entry
{(row['changes_summary'] or '').strip()}
""")
    print(f"exported {cfg['name']} iteration {row['iteration']} ({row['entry_id']}, {row['cycles_per_second']:,.0f} cyc/s) to {out}")
    print(f"build:  cd {out} && make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check")
    print(f"run:    ./build/run_soc --elf prog.riscv --max-cycles 50000000 [--dump-counters]")


if __name__ == "__main__":
    main()
