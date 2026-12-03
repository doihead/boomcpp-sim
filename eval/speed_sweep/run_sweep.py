#!/usr/bin/env python3
"""Time a simulator on the benchmark programs, the way the speed loop times its trees (loop/speed_manager.py).

Programs run `slots` at a time, each pinned with taskset to its own `threads` cores. Wall time is measured from process
start to exit. Speed is core cycles / wall seconds. A run counts as ok only when the program exits 0 after exactly its
RTL core-cycle count (benchmarks/manifest.json).

  run_sweep.py --sim boomcpp   --bin simulators/megaboom/build/run_soc   --config megaboom --out mega_boomcpp.jsonl
  run_sweep.py --sim verilator --bin <verilate.sh outdir>/simulator     --config megaboom --threads 4 --out mega_v4.jsonl

--shard K/N runs every N-th program starting at K, to split a sweep over N machines. Results from interrupted runs
are kept: programs already in --out are skipped.

The paper's sweep ran each simulator on its own c7a.4xlarge node (16 cores): boomcpp and Verilator 1T with 16 slots of
1 thread, Verilator 4T with 4 slots of 4 threads.
"""
import argparse, json, os, queue, re, socket, subprocess, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
RUN_RE = re.compile(r"run: (\d+) core cycles in ([\d.]+) s \(([\d.]+) cyc/s\), (program finished|stopped \([^)]*\)) exit=(-?\d+)")
VCYC_RE = re.compile(r"\*\*\* PASSED \*\*\* Completed after\s+(\d+) simulation cycles")
VFAIL_RE = re.compile(r"\*\*\* FAILED \*\*\*.*|Assertion failed.*|%Error.*", re.M)


def command(sim: str, binary: Path, elf: Path, rtl: int) -> list[str]:
    cap = int(rtl * 1.5) + 1000                                   # core cycles; a run that reaches it is not ok
    if sim == "boomcpp":
        return [str(binary), "--elf", str(elf), "--max-cycles", str(cap)]
    # the Chipyard harness counts cycles of its 2x clock
    return [str(binary), "+permissive", f"+max-cycles={2 * cap}", f"+loadmem={elf}", "+permissive-off", str(elf)]


def run_one(sim: str, binary: Path, bench: str, p: dict, config: str, cores: list[int], timeout: int) -> dict:
    elf = REPO / "benchmarks" / p["image"]; rtl = p["rtl_cycles"][config]
    cmd = ["taskset", "-c", ",".join(map(str, cores))] + command(sim, binary, elf, rtl)
    t0 = time.time()
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=REPO, stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired:
        return {"bench": bench, "sim": sim, "ok": False, "wall": time.time() - t0, "error": f"timeout {timeout}s"}
    wall = time.time() - t0; out = r.stdout + r.stderr
    res = {"bench": bench, "split": p["split"], "sim": sim, "config": config, "rtl_cycles": rtl, "wall": wall,
           "rc": r.returncode, "threads": len(cores)}
    if sim == "boomcpp":
        m = next((m for line in reversed(out.splitlines()) if (m := RUN_RE.search(line))), None)
        cyc = int(m.group(1)) if m else 0
        res.update(cycles=cyc, ok=bool(m and m.group(4) == "program finished" and m.group(5) == "0" and r.returncode == 0 and cyc == rtl))
    else:
        m = VCYC_RE.search(out); h = int(m.group(1)) if m else 0
        res.update(cycles=h // 2, ok=bool(m and h == 2 * rtl and r.returncode == 0))
    res["cyc_s"] = res["cycles"] / wall if wall > 0 else 0.0
    if not res["ok"]:
        f = VFAIL_RE.search(out); res["error"] = (f.group(0) if f else out[-600:])[:600]
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sim", required=True, choices=["boomcpp", "verilator"])
    ap.add_argument("--bin", required=True, help="run_soc (boomcpp) or the Verilator simulator (verilate.sh)")
    ap.add_argument("--config", required=True, choices=["megaboom", "mediumboom"], help="whose RTL cycle counts to check against")
    ap.add_argument("--manifest", default=str(REPO / "benchmarks" / "manifest.json"))
    ap.add_argument("--bench", nargs="*", help="only these programs")
    ap.add_argument("--shard", default="0/1", help="K/N: every N-th program starting at K")
    ap.add_argument("--threads", type=int, default=1, help="cores per run (= Verilator --threads)")
    ap.add_argument("--slots", type=int, default=None, help="concurrent runs (default: cores / threads)")
    ap.add_argument("--timeout", type=int, default=6 * 3600)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    binary = Path(a.bin).resolve()
    progs = json.load(open(a.manifest))["programs"]
    names = sorted(progs, key=lambda n: -progs[n]["rtl_cycles"][a.config])   # longest first
    if a.bench: names = [n for n in names if n in a.bench]
    k, n = map(int, a.shard.split("/")); names = names[k::n]
    done = {json.loads(l)["bench"] for l in open(a.out)} if Path(a.out).exists() else set()
    names = [b for b in names if b not in done]
    cpus = sorted(os.sched_getaffinity(0)); slots = a.slots or max(1, len(cpus) // a.threads)
    print(f"[sweep] {a.sim} {binary}: {len(names)} programs ({len(done)} already in {a.out}), "
          f"{slots} slots x {a.threads} threads on {len(cpus)} cpus", flush=True)
    free = queue.Queue()                                        # a run takes a core group and returns it: runs never share cores
    for i in range(slots): free.put(cpus[i * a.threads:(i + 1) * a.threads])

    def job(b):
        cores = free.get()
        try: r = run_one(a.sim, binary, b, progs[b], a.config, cores, a.timeout)
        finally: free.put(cores)
        print(f"[sweep] {'ok ' if r['ok'] else 'BAD'} {b:24} cycles={r.get('cycles')} rtl={progs[b]['rtl_cycles'][a.config]} "
              f"wall={r['wall']:.1f}s {r.get('cyc_s', 0):,.0f} cyc/s {r.get('error', '')[:120]}", flush=True)
        with open(a.out, "a") as f: f.write(json.dumps(r) + "\n")
        return r

    with ThreadPoolExecutor(max_workers=slots) as ex: rows = list(ex.map(job, names))
    good = [r["cyc_s"] for r in rows if r["ok"]]
    print(f"[sweep] {len(good)}/{len(rows)} ok, mean {sum(good) / max(1, len(good)):,.0f} cyc/s", flush=True)


if __name__ == "__main__":
    main()
