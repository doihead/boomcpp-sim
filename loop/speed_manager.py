#!/usr/bin/env python3
"""boomcpp speed loop: ONE agent lineage that makes the stitched simulator faster while every module
stays cycle-exact.  No fan-out of agents; only the official evaluation is parallel (over programs).

  python3 loop/submit.py speed mega [--max-turns 40] [--target 200000] [--seed-only]     (or by hand:)
  ray job submit --address http://<head>:<dashboard port> --no-wait --working-dir . \
     --runtime-env-json '{"excludes": ["chipyard", "build", "loops", "traces/*.bct", "**/__pycache__"], "env_vars": {"RAY_ADDRESS": "<head>:<gcs port>",
        "BOOMCPP_CONFIG": "mega", "BOOMCPP_LOOPS_DIR": "<repo>/loops/mega", "BOOMCPP_CHIPYARD": "<chipyard checkout>", "BOOMCPP_TRACE_BUCKET": "<your bucket>",
        "BOOMCPP_SNAPSHOT_DIR": "<repo>/snapshots/speed_mega", "BOOMCPP_SPEED_MODEL": "claude-fable-5-1", "BOOMCPP_SPEED_EFFORT": "high"}}' \
     -- python -m loop.speed_manager [--max-turns 40] [--target 200000] [--seed-only]

One turn:
  1. parent = best ACCEPTED entry of loops/speed/loop.db (seed: the head's tree, evaluated first);
  2. a whole cpp node gets a workspace: base tree (+ RTL reference) overlaid with the parent's editable
     tree, the pinned manifest, smoke traces (all modules) and timing programs, and the helper scripts;
  3. the agent (Fable 5.1, high effort) edits the tree with a bash tool on that node and a preflight tool
     that runs the official evaluation on the rest of the pool; it leaves NOTES.md (3 sentences);
  4. official evaluation of the final tree: contract check, G1 (every training trace, every module
     compared), G2 (holdout programs standalone: exit 0, cycles == RTL), T (training programs timed);
  5. accept iff contract+G1+G2 pass and mean cyc/s > parent; accepted trees are snapshotted.
Stops when the accepted score reaches --target or the turn budget is spent.
"""
from __future__ import annotations
import argparse, base64, hashlib, io, json, os, re, sqlite3, sys, tarfile, time, traceback
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE / "loop"))
import ray
from ray.util.scheduling_strategies import NodeAffinitySchedulingStrategy
from chia.base.ChiaFunction import ChiaFunction, get
from chia.base.tools.ChiaTool import ChiaTool
from chia.models.claude import ClaudeCodeLLM
from chia.trace import MetricsLogger
from db import LoopDB, pack_module_dir, unpack_module_dir
import manager as M          # base tree tarball, manifest/corpus helpers, WorkspaceBash, rate-limit holds, env knobs
from names import tool_name, names_check   # MCP tool names are capped at 128 chars by the API (see names.py)

MODEL_ID = os.environ.get("BOOMCPP_SPEED_MODEL", "claude-fable-5-1")
EFFORT = os.environ.get("BOOMCPP_SPEED_EFFORT", "high")
CPP_RES = M.CPP_RES
CPP_NODE = float(os.environ.get("BOOMCPP_CPP_NODE", "16"))        # cpp units of one whole node (timing needs a quiet node)
LOOPS_DIR = M.LOOPS_DIR; SPEED_DIR = LOOPS_DIR / "speed"
SNAPSHOT_DIR = Path(os.environ.get("BOOMCPP_SNAPSHOT_DIR", str(HERE.parent / "boomcpp_snapshots" / ("speed_" + M.CONFIG if M.CONFIG else "speed"))))
CACHE_ROOT = os.environ.get("BOOMCPP_SPEED_CACHE", M.CACHE_ROOT); WS_ROOT = os.environ.get("BOOMCPP_SPEED_WS", "/home/ray/boomcpp_speed"); BUILD_ROOT = os.environ.get("BOOMCPP_SPEED_BUILDS", "/home/ray/boomcpp_speed/builds")
MAX_PREFLIGHT = int(os.environ.get("BOOMCPP_MAX_PREFLIGHT", "2"))

PINNED = ["kernel/bits.hh", "kernel/trace.hh", "kernel/trace.cc", "kernel/check.hh", "tools/eval_merged_main.cc", "harness/gen_ports.py", "harness/bct.py",
          "harness/bctdump.py", "harness/fetch_bench.py", "harness/fetch_traces.py", "harness/ensure_zstd.sh", "loop/contract_check.py", "modules.yaml"]
EDITABLE = ["kernel", "harness", "tools", "modules", "tests", "docs", "Makefile", "THREADS"]
# module mode (--mode modules): several agents, one module each, merged into the single lineage per round
MODULE_MODEL = os.environ.get("BOOMCPP_MODULE_MODEL", "claude-opus-5-5")
MODULE_EFFORT = os.environ.get("BOOMCPP_MODULE_EFFORT", "medium")
MOD_BUILD_ROOT = os.environ.get("BOOMCPP_SPEED_MODBUILDS", "/home/ray/boomcpp_speed/modbuilds")      # what an entry's tree blob holds
RUN_RE = re.compile(r"run: (\d+) core cycles in ([\d.]+) s \(([\d.]+) cyc/s\), (program finished|stopped \([^)]*\)) exit=(-?\d+)")

# ------------------------------------------------------------------ tree blobs
def pack_tree(root: Path) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        for rel in EDITABLE:
            p = root / rel
            if p.exists(): tf.add(p, arcname=rel, filter=lambda ti: None if ("__pycache__" in ti.name or ti.name.endswith((".pyc", ".o", ".gcda", ".gcno")) or ti.size > 50_000_000) else ti)
    return buf.getvalue()

def seed_tree() -> bytes:
    """The seed of the speed lineage: for the legacy layout the repo tree; for a configuration, the tree overlay
    (BOOMCPP_TREE_OVERLAY, e.g. the fastest Medium kernel) with the configuration's frozen models."""
    if not M.CONFIG and not M.TREE_OVERLAY: return pack_tree(HERE)
    import shutil, tempfile
    d = Path(tempfile.mkdtemp(prefix="boomcpp_seed_"))
    for rel in EDITABLE:
        src = (Path(M.TREE_OVERLAY) / rel) if (M.TREE_OVERLAY and (Path(M.TREE_OVERLAY) / rel).exists()) else (HERE / rel)
        if rel == "modules": src = M.CFG["modules"]
        if src.exists(): (shutil.copytree if src.is_dir() else shutil.copy)(src, d / rel, **({"symlinks": False} if src.is_dir() else {}))
    blob = pack_tree(d); shutil.rmtree(d, ignore_errors=True); return blob

def pinned_manifest(root: Path) -> dict:
    """Pinned files as they appear in a workspace: repo files, plus the CONFIGURATION's modules.yaml and specs (which the
    workspace carries at the legacy locations modules.yaml and traces/specs)."""
    files = {rel: hashlib.sha256((root / rel).read_bytes()).hexdigest() for rel in PINNED if rel != "modules.yaml" and (root / rel).exists()}
    files["modules.yaml"] = hashlib.sha256(M.CFG["manifest"].read_bytes()).hexdigest()
    for p in sorted(Path(M.CFG["specs"]).glob("*")):
        if p.is_file(): files["traces/specs/" + p.name] = hashlib.sha256(p.read_bytes()).hexdigest()
    return {"files": files, "created": datetime.now().isoformat(timespec="seconds")}

def trace_ids() -> list[str]:
    return sorted({m.get("trace_module", mid) for mid, m in M.manifest().items() if m.get("role") != "absorb"})   # absorbed modules have no trace

def bench_files() -> list[str]:
    return ["run.json", "bench.elf"] + [f"{t}.bct" for t in trace_ids()]

def presigned_all(s3, bench_list: list[str]) -> dict:
    files = bench_files()
    return {b: {fn: u for fn in files if (u := M.bench_url(s3, b, fn)) is not None} for b in bench_list}   # ckpt bench.elf -> checkpoint bucket

# ------------------------------------------------------------------ worker-side helpers
def _extract(base: bytes, blob: bytes, dst: Path, pinned: dict | None):
    import shutil
    shutil.rmtree(dst, ignore_errors=True); dst.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(base), mode="r:gz") as tf: tf.extractall(dst)
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:gz") as tf: tf.extractall(dst)     # editable tree of the entry overlays the base
    if pinned is not None: (dst / "pinned.json").write_text(json.dumps(pinned))

def _overlay_pinned(base: bytes, dst: Path):
    """Restore the head's copies of the pinned files into a tree (official eval)."""
    with tarfile.open(fileobj=io.BytesIO(base), mode="r:gz") as tf:
        for rel in PINNED:
            try: ti = tf.getmember(rel)
            except KeyError: continue
            (dst / rel).parent.mkdir(parents=True, exist_ok=True); (dst / rel).write_bytes(tf.extractfile(ti).read())
        for ti in tf.getmembers():
            if ti.name.startswith("traces/specs/") and ti.isfile(): (dst / ti.name).write_bytes(tf.extractfile(ti).read())

def _zstd_dir(p: Path) -> str:
    import subprocess
    z = subprocess.run(["bash", str(p / "harness/ensure_zstd.sh")], capture_output=True, text=True)
    return (z.stdout.strip().splitlines() or ["system"])[-1]

def _build_targets(p: Path) -> tuple[str, ...]:
    """ports_all + check_bin + run_soc, plus the x86-64-v3 portability compile when the tree's Makefile has the target
    (2026-10-11: trees must build without AVX-512; older entries without the target are evaluated as before)."""
    mk = p / "Makefile"
    extra = ("portable_check",) if mk.exists() and "portable_check:" in mk.read_text() else ()
    return ("ports_all", "check_bin", "run_soc") + extra

def _make(p: Path, zstd_dir: str, *targets: str, timeout: int = 3600) -> tuple[bool, str]:
    import subprocess
    r = subprocess.run(["make", f"PY={sys.executable}", f"ZSTD_DIR={zstd_dir}", "-j4", *targets], cwd=p, capture_output=True, text=True, timeout=timeout)
    return r.returncode == 0, (r.stdout + r.stderr)[-6000:]

def _fetch(p: Path, urls_path: Path, bench_list: list[str], files: list[str], optional=("bench.elf",)) -> str:
    import subprocess
    r = subprocess.run([sys.executable, str(p / "harness/fetch_bench.py"), "--cache", CACHE_ROOT, "--urls-json", str(urls_path), "--bench", *bench_list, "--files", *files, "--optional", *optional],
                       capture_output=True, text=True, timeout=3600)
    return r.stderr[-3000:] if r.returncode else ""

def _ensure_build(base: bytes, blob: bytes, pinned: dict) -> dict:
    """Per-node build cache of an evaluated tree (pinned files overlaid): builds/<hash>/ with eval_merged_check + run_soc."""
    import fcntl, subprocess
    h = hashlib.sha256(hashlib.sha256(base).digest() + blob + json.dumps(pinned, sort_keys=True).encode()).hexdigest()[:16]
    Path(BUILD_ROOT).mkdir(parents=True, exist_ok=True); d = Path(BUILD_ROOT) / h      # never touch d before holding the lock
    with open(Path(BUILD_ROOT) / f"{h}.lock", "w") as lk:
        fcntl.flock(lk, fcntl.LOCK_EX)
        if (d / "BUILD_OK").exists(): return {"ok": True, "dir": str(d), "hash": h, "log": "(cached)", "contract": json.loads((d / "contract.json").read_text())}
        _extract(base, blob, d, pinned); _overlay_pinned(base, d)
        subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "zstandard", "pyyaml"], capture_output=True, text=True)
        z = _zstd_dir(d); (d / "zstd_dir.txt").write_text(z)
        c = subprocess.run([sys.executable, str(d / "loop/contract_check.py"), "--root", str(d), "--pinned", str(d / "pinned.json"), "--json", str(d / "contract.json")], capture_output=True, text=True)
        contract = json.loads((d / "contract.json").read_text()) if (d / "contract.json").exists() else {"ok": False, "problems": [c.stdout + c.stderr]}
        t0 = time.time(); ok, log = _make(d, z, *_build_targets(d))
        if ok and contract["ok"]: (d / "BUILD_OK").write_text("1")
        return {"ok": ok, "dir": str(d), "hash": h, "log": log, "contract": contract, "build_seconds": time.time() - t0}

def _run_soc(d: Path, elf: Path, max_cycles: int = 40_000_000, timeout: int = 3600, taskset: str = "") -> dict:
    import subprocess
    env = {k: v for k, v in os.environ.items() if k != "OMP_NUM_THREADS"}      # Ray workers export OMP_NUM_THREADS=1; threaded runners must see every core
    cmd = (["taskset", "-c", taskset] if taskset else []) + [str(d / "build/run_soc"), "--elf", str(elf), "--max-cycles", str(max_cycles)]
    t0 = time.time()
    try: r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, cwd=d, env=env)
    except subprocess.TimeoutExpired: return {"cycles": 0, "wall": time.time() - t0, "finished": False, "exit": None, "rc": None, "error": f"timeout {timeout}s"}
    wall = time.time() - t0; m = None
    for line in r.stderr.splitlines()[::-1]:
        m = RUN_RE.search(line)
        if m: break
    if not m: return {"cycles": 0, "wall": wall, "finished": False, "exit": None, "rc": r.returncode, "error": (r.stderr or r.stdout)[-800:]}
    return {"cycles": int(m.group(1)), "wall": wall, "finished": m.group(4) == "program finished", "exit": int(m.group(5)), "rc": r.returncode, "reported_cyc_s": float(m.group(3))}

@ray.remote(resources={CPP_RES: 1})
def g1_task(base, blob, pinned, bench: str, urls: dict, cap: int = 0) -> dict:
    """Lockstep check of one training trace with every module compared; cap > 0 limits the cycles (per-turn gate)."""
    import subprocess
    b = _ensure_build(base, blob, pinned)
    if not b["ok"]: return {"bench": bench, "ok": False, "error": "build failed", "build": b, "contract": b["contract"]}
    d = Path(b["dir"]); u = d / f"urls_{bench}.json"; u.write_text(json.dumps({bench: urls}))
    err = _fetch(d, u, [bench], [f for f in bench_files() if f != "bench.elf"])
    if err: return {"bench": bench, "ok": False, "error": "fetch: " + err, "contract": b["contract"]}
    js = d / f"g1_{bench}.json"
    t0 = time.time()
    r = subprocess.run([str(d / "build/eval_merged_check"), "--bench-dir", f"{CACHE_ROOT}/{bench}", "--check-all", "--json", str(js), *(["--max-cycles", str(cap)] if cap > 0 else [])], capture_output=True, text=True, timeout=7200, cwd=d)
    res = json.loads(js.read_text()) if js.exists() else {"ok": False, "cycles": 0, "matched": 0, "where": "no output"}
    res.update(bench=bench, detail=r.stderr[-1200:] if not res.get("ok") else "", build_hash=b["hash"], contract=b["contract"], cap=cap, wall=time.time() - t0)
    return res

@ray.remote(resources={CPP_RES: 1})
def g2_task(base, blob, pinned, bench: str, urls: dict) -> dict:
    """Standalone holdout program: must finish with exit 0 and the RTL's cycle count."""
    b = _ensure_build(base, blob, pinned)
    if not b["ok"]: return {"bench": bench, "ok": False, "error": "build failed", "build": b, "contract": b["contract"]}
    d = Path(b["dir"]); u = d / f"urls_{bench}.json"; u.write_text(json.dumps({bench: urls}))
    err = _fetch(d, u, [bench], ["run.json", "bench.elf"], optional=())
    if err: return {"bench": bench, "ok": False, "error": "fetch: " + err}
    rtl = json.load(open(f"{CACHE_ROOT}/{bench}/run.json"))["cycles"]
    r = _run_soc(d, Path(f"{CACHE_ROOT}/{bench}/bench.elf"), max_cycles=int(rtl * 1.5) + 1000)
    r.update(bench=bench, rtl_cycles=rtl, ok=bool(r["finished"] and r["exit"] == 0 and r["cycles"] == rtl and r["rc"] == 0))
    return r

CKPT_TASK_MEM = int(os.environ.get("BOOMCPP_CKPT_TASK_MEM", str(12 * 1024**3)))   # a checkpoint image is loaded whole (up to 9.5 GB)
def g2_for(bench: str):
    """g2_task with a memory reservation for checkpoint windows (their ELF is the memory image, 1.3-9.5 GB)."""
    return g2_task.options(memory=CKPT_TASK_MEM) if bench in M.ckpt_benches() else g2_task

@ray.remote(resources={CPP_RES: CPP_NODE - 1})      # a node with a module turn's two tool actors (0.2) must still qualify as "whole"
def t_task(base, blob, pinned, bench_list: list[str], urls: dict, profile: bool = False) -> dict:
    """Timed standalone runs of training programs on a whole node.  The tree declares its thread count in
    THREADS (default 1); 16 // THREADS programs run concurrently, each pinned to its own cores with taskset,
    so a single-threaded tree uses the whole node and a threaded one gets quiet cores.  Cycle counts must equal the RTL."""
    import subprocess
    from concurrent.futures import ThreadPoolExecutor
    b = _ensure_build(base, blob, pinned)
    if not b["ok"]: return {"rows": [{"bench": x, "ok": False, "error": "build failed"} for x in bench_list], "build": b, "contract": b["contract"]}
    d = Path(b["dir"]); u = d / "urls_t.json"; u.write_text(json.dumps(urls))
    err = _fetch(d, u, bench_list, ["run.json", "bench.elf"], optional=())
    ncpu = len(os.sched_getaffinity(0))
    try: threads = max(1, min(ncpu, int((d / "THREADS").read_text().strip()))) if (d / "THREADS").exists() else 1
    except ValueError: threads = 1
    slots = max(1, ncpu // threads); cpus = sorted(os.sched_getaffinity(0))
    def run_one(args):
        i, bench = args
        rj = Path(f"{CACHE_ROOT}/{bench}/run.json"); elf = Path(f"{CACHE_ROOT}/{bench}/bench.elf")
        if not rj.exists() or not elf.exists(): return {"bench": bench, "ok": False, "error": "missing program: " + err[-300:]}
        rtl = json.load(open(rj))["cycles"]
        pin = cpus[(i % slots) * threads:(i % slots) * threads + threads]
        r = _run_soc(d, elf, max_cycles=int(rtl * 1.5) + 1000, taskset=",".join(map(str, pin)))
        r.update(bench=bench, rtl_cycles=rtl, ok=bool(r["finished"] and r["exit"] == 0 and r["cycles"] == rtl and r["rc"] == 0), cyc_s=(r["cycles"] / r["wall"]) if r["wall"] > 0 else 0.0, threads=threads)
        return r
    with ThreadPoolExecutor(max_workers=slots) as ex: rows = list(ex.map(run_one, enumerate(bench_list)))
    prof = ""
    okrows = [r for r in rows if r.get("ok")]
    if profile and okrows:
        # profile the LONGEST program of the batch (capped at 3M cycles inside profile_text): the first program of a batch is
        # often a few-thousand-cycle microbench, which gave gprof ~36 samples and a meaningless profile (Mega turns 1-2)
        longest = max(okrows, key=lambda r: r.get("rtl_cycles", 0))
        prof = f"(program {longest['bench']}, {min(longest.get('rtl_cycles', 0), 3_000_000):,} cycles)\n" + profile_text(d, Path(f"{CACHE_ROOT}/{longest['bench']}/bench.elf"))
    stats = ""
    if profile:
        tb = [x for x in bench_list if Path(f"{CACHE_ROOT}/{x}/TOP.chiptop0.system.bct").exists()]
        if tb:
            env = dict(os.environ, BOOMCPP_ITER_STATS="1")
            s = subprocess.run([str(d / "build/eval_merged_check"), "--bench-dir", f"{CACHE_ROOT}/{tb[0]}", "--check-all", "--max-cycles", "200000"], capture_output=True, text=True, timeout=1800, env=env, cwd=d)
            stats = s.stderr[-4000:]
    return {"rows": rows, "profile": prof, "iterstats": stats, "build_hash": b["hash"], "build_seconds": b.get("build_seconds"), "contract": b["contract"], "threads": threads, "slots": slots}

def profile_text(d: Path, elf: Path) -> str:
    """perf top-40 (or gprof fallback) of one standalone run."""
    import shutil, subprocess
    if shutil.which("perf"):
        data = d / "perf.data"
        subprocess.run(["perf", "record", "-g", "-F", "2000", "-o", str(data), str(d / "build/run_soc"), "--elf", str(elf), "--max-cycles", "3000000"], capture_output=True, text=True, timeout=1800, cwd=d)
        r = subprocess.run(["perf", "report", "-i", str(data), "--stdio", "--no-children", "--percent-limit", "0.7", "-g", "none"], capture_output=True, text=True, timeout=600, cwd=d)
        lines = [l for l in r.stdout.splitlines() if l.strip() and not l.startswith("#")]
        if lines: return _with_categories("\n".join(lines[:40]))
    ok, log = _make(d, (d / "zstd_dir.txt").read_text().strip() if (d / "zstd_dir.txt").exists() else "system", "build/run_soc_prof")
    if not ok: return "(no perf; gprof build failed)\n" + log[-800:]
    subprocess.run([str(d / "build/run_soc_prof"), "--elf", str(elf), "--max-cycles", "3000000"], capture_output=True, text=True, timeout=1800, cwd=d)
    r = subprocess.run(["gprof", "-b", "-p", str(d / "build/run_soc_prof"), str(d / "gmon.out")], capture_output=True, text=True, timeout=600, cwd=d)
    return _with_categories("\n".join(r.stdout.splitlines()[:45]))

def _with_categories(flat: str) -> str:
    """Flat profile + the per-mechanism grouping (latch / change-checks / glue / leaf-eval / runtime), see loop/profile_categories.py."""
    try:
        from profile_categories import breakdown
        return flat + "\n" + breakdown(flat)
    except Exception as e:
        return flat + f"\n(profile categories unavailable: {e})"

def _ready(futs: list) -> list:
    """Subset of Ray object refs that are already complete (non-blocking)."""
    if not futs: return []
    done, _ = ray.wait(list(futs), num_returns=len(futs), timeout=0)
    return done

# ------------------------------------------------------------------ official evaluation (fan-out)
G1_CAP = int(os.environ.get("BOOMCPP_G1_CAP", "1000000"))      # per-turn gate: lockstep cycles per trace; accepted entries get the full run in the background

def official_eval(base_ref, blob: bytes, pinned: dict, g1: list[str], g2: list[str], tprogs: list[str], urls: dict, log, profile=True, n_tbatches: int = 3, g1_cap: int = G1_CAP) -> dict:
    """Run contract + G1 (capped) + G2 + T over the pool; returns the score dict.  `urls` = presigned per bench."""
    t0 = time.time(); blob_ref = ray.put(blob)
    f1 = [g1_task.remote(base_ref, blob_ref, pinned, b, urls[b], g1_cap) for b in g1]
    f2 = [g2_for(b).remote(base_ref, blob_ref, pinned, b, urls[b]) for b in g2]
    batches = [tprogs[i::n_tbatches] for i in range(n_tbatches)] if tprogs else []
    f3 = [t_task.remote(base_ref, blob_ref, pinned, bl, {b: urls[b] for b in bl}, profile=(profile and i == 0)) for i, bl in enumerate(batches) if bl]
    r1 = ray.get(f1); r2 = ray.get(f2); r3 = ray.get(f3)
    rows = [row for r in r3 for row in r["rows"]]
    contract = next((r["contract"] for r in r1 + r2 + r3 if isinstance(r, dict) and r.get("contract")), None)
    builds = [r["build"] for r in r1 + r2 + r3 if isinstance(r, dict) and r.get("build")]     # only failed builds carry the log
    build_ok = not builds
    build_log = builds[0]["log"] if builds else ""
    ok1 = all(r.get("ok") for r in r1); ok2 = all(r.get("ok") for r in r2)
    good = [r["cyc_s"] for r in rows if r.get("ok")]
    mean = sum(good) / len(good) if good and len(good) == len(rows) else 0.0
    score = {"build_ok": build_ok, "build_log": build_log, "contract": contract or {"ok": False, "problems": ["no contract result"]},
             "g1": {"ok": ok1, "cap": g1_cap, "traces": len(r1), "matched": sum(1 for r in r1 if r.get("ok")), "cycles": sum(r.get("cycles", 0) for r in r1), "matched_cycles": sum(r.get("matched", 0) for r in r1), "longest_wall": max([r.get("wall", 0) for r in r1] or [0]),
                    "fails": [{k: r.get(k) for k in ("bench", "where", "matched", "cycles", "detail", "error")} for r in r1 if not r.get("ok")][:5]},
             "g2": {"ok": ok2, "programs": len(r2), "passed": sum(1 for r in r2 if r.get("ok")), "fails": [{k: r.get(k) for k in ("bench", "cycles", "rtl_cycles", "finished", "exit", "error")} for r in r2 if not r.get("ok")][:5]},
             "t": {"mean_cyc_s": mean, "programs": len(rows), "passed": len(good), "rows": [{k: r.get(k) for k in ("bench", "cycles", "rtl_cycles", "wall", "cyc_s", "ok", "error")} for r in rows], "threads": next((r.get("threads") for r in r3 if r.get("threads")), 1)},
             "profile": next((r.get("profile", "") for r in r3 if r.get("profile")), ""), "iterstats": next((r.get("iterstats", "") for r in r3 if r.get("iterstats")), ""),
             "eval_seconds": time.time() - t0}
    score["accepted_shape"] = bool(score["build_ok"] and score["contract"]["ok"] and ok1 and ok2 and len(good) == len(rows) and rows)
    log(f"[speed] eval: build={'ok' if build_ok else 'FAIL'} contract={'ok' if score['contract']['ok'] else 'FAIL'} G1 {score['g1']['matched']}/{score['g1']['traces']} (cap {g1_cap:,}) G2 {score['g2']['passed']}/{score['g2']['programs']} T {len(good)}/{len(rows)} mean {mean:,.0f} cyc/s [{(time.time()-t0)/60:.1f} min]")
    return score

def summarize(score: dict) -> str:
    s = score; out = [f"build {'ok' if s['build_ok'] else 'FAILED'}; contract {'ok' if s['contract']['ok'] else 'FAIL: ' + '; '.join(s['contract']['problems'][:4])}",
                      f"G1 lockstep: {s['g1']['matched']}/{s['g1']['traces']} traces exact (first {s['g1'].get('cap') or 'all'} cycles of each)" + (f"; first failures: {json.dumps(s['g1']['fails'])[:900]}" if s['g1']['fails'] else ""),
                      f"G2 holdout standalone: {s['g2']['passed']}/{s['g2']['programs']} programs exit 0 with the RTL cycle count" + (f"; failures: {json.dumps(s['g2']['fails'])[:900]}" if s['g2']['fails'] else ""),
                      f"T timing: {s['t']['passed']}/{s['t']['programs']} programs ok; MEAN {s['t']['mean_cyc_s']:,.0f} cyc/s"]
    if not s["build_ok"] and s.get("build_log"): out.append("build log tail:\n" + s["build_log"][-1500:])
    slow = sorted([r for r in s["t"]["rows"] if r.get("ok")], key=lambda r: r["cyc_s"])[:5]
    if slow: out.append("slowest programs: " + ", ".join(f"{r['bench']} {r['cyc_s']:,.0f}" for r in slow))
    return "\n".join(out)

# ------------------------------------------------------------------ workspace + agent tools
def _prune_workspaces(root: str, keep: str, pattern: str, max_age_h: float) -> list[str]:
    """Remove sibling workspaces of `keep` under `root` matching `pattern` that have not been touched for max_age_h hours.
    Workspaces are scratch (the lineage lives in the DB blobs and the snapshots); abandoned and finished turns used to leave
    them on the agent node forever (2026-10-10: 75 iterations' worth)."""
    import shutil, glob
    gone = []
    for d in glob.glob(os.path.join(root, pattern)):
        if os.path.abspath(d) == os.path.abspath(keep) or not os.path.isdir(d): continue
        try:
            if time.time() - os.path.getmtime(d) > max_age_h * 3600: shutil.rmtree(d, ignore_errors=True); gone.append(os.path.basename(d))
        except Exception: pass
    return gone

@ChiaFunction(resources={CPP_RES: 4})
def prepare_speed_workspace(ws: str, base: bytes, blob: bytes, pinned: dict, urls: dict, smoke: list[str], timing: list[str]) -> dict:
    import subprocess
    pruned = _prune_workspaces(os.path.dirname(ws.rstrip("/")), ws, "iter*", 6)      # one whole-tree turn runs at a time
    p = Path(ws); _extract(base, blob, p, pinned)
    (p / "urls.json").write_text(json.dumps(urls)); (p / "pruned_workspaces.txt").write_text("\n".join(pruned))
    subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "zstandard", "pyyaml"], capture_output=True, text=True)
    err = _fetch(p, p / "urls.json", smoke, bench_files()) + _fetch(p, p / "urls.json", timing, ["run.json", "bench.elf"], optional=())
    z = _zstd_dir(p); (p / "zstd_dir.txt").write_text(z)
    ok, log = _make(p, z, *_build_targets(p))
    (p / "smoke_benches.txt").write_text("\n".join(smoke) + "\n"); (p / "timing_benches.txt").write_text("\n".join(timing) + "\n")
    py = sys.executable
    (p / "eval-local.sh").write_text(f"""#!/bin/bash
# quick gate: build check_bin + run_soc, lockstep-check the smoke traces (every module compared), time the timing programs
cd {p}; unset OMP_NUM_THREADS
make PY={py} ZSTD_DIR={z} -j4 ports_all check_bin run_soc $(grep -q '^portable_check:' Makefile && echo portable_check) > build/eval-local.build.log 2>&1 || {{ echo "BUILD FAILED (build/eval-local.build.log):"; grep -E "error|Error" build/eval-local.build.log | head -20; exit 1; }}
fail=0
for b in $(cat smoke_benches.txt); do
  echo "== lockstep $b"; ./build/eval_merged_check --bench-dir {CACHE_ROOT}/$b --check-all 2>&1 | head -8 || fail=1
  ./build/eval_merged_check --bench-dir {CACHE_ROOT}/$b --check-all >/dev/null 2>&1 || fail=1
done
sum=0; n=0
for b in $(cat timing_benches.txt); do
  rtl=$({py} -c "import json;print(json.load(open('{CACHE_ROOT}/$b/run.json'))['cycles'])")
  t0=$(date +%s.%N); line=$(./build/run_soc --elf {CACHE_ROOT}/$b/bench.elf --max-cycles $((rtl*3/2+1000)) 2>&1 | grep '^run:' | tail -1); rc=$?; t1=$(date +%s.%N)
  cyc=$(echo "$line" | sed -E 's/run: ([0-9]+) core.*/\\1/'); cs=$({py} -c "print(int($cyc/($t1-$t0)) if '$cyc'.isdigit() else 0)")
  echo "== standalone $b: $line  | rtl=$rtl wall=$({py} -c "print(round($t1-$t0,2))")s -> $cs cyc/s"
  [ "$cyc" = "$rtl" ] || {{ echo "   CYCLE COUNT DIFFERS FROM RTL"; fail=1; }}
  sum=$((sum+cs)); n=$((n+1))
done
echo "SCORE mean_cyc_s=$((sum/n)) smoke_and_cycles_ok=$([ $fail = 0 ] && echo yes || echo NO)"
exit $fail
""")
    def _cycles(b):
        try: return json.load(open(f"{CACHE_ROOT}/{b}/run.json"))["cycles"]
        except Exception: return 0
    first_t = max(timing, key=_cycles) if timing else smoke[0]     # default profile target: the longest timed program (see t_task)
    (p / "profile.sh").write_text(f"""#!/bin/bash
# perf (or gprof) profile of one standalone run.  usage: ./profile.sh [bench]   (default {first_t})
cd {p}; b=${{1:-{first_t}}}; unset OMP_NUM_THREADS
make PY={py} ZSTD_DIR={z} -j4 run_soc >/dev/null 2>&1 || {{ echo BUILD FAILED; exit 1; }}
if which perf >/dev/null 2>&1; then
  perf record -g -F 2000 -o build/perf.data ./build/run_soc --elf {CACHE_ROOT}/$b/bench.elf --max-cycles 3000000 >/dev/null 2>&1
  perf report -i build/perf.data --stdio --no-children --percent-limit 0.5 -g none 2>/dev/null | grep -v '^#' | grep -v '^$' | head -60 | {py} loop/profile_categories.py
else
  make PY={py} ZSTD_DIR={z} build/run_soc_prof >/dev/null 2>&1 && ./build/run_soc_prof --elf {CACHE_ROOT}/$b/bench.elf --max-cycles 3000000 >/dev/null 2>&1 && gprof -b -p build/run_soc_prof gmon.out | head -50 | {py} loop/profile_categories.py
fi
""")
    (p / "iterstats.sh").write_text(f"""#!/bin/bash
# evaluations per module per cycle and fixpoint iterations per level (needs the tree's print_stats hook)
cd {p}; b=${{1:-$(head -1 smoke_benches.txt)}}
make PY={py} ZSTD_DIR={z} -j4 check_bin >/dev/null 2>&1 || {{ echo BUILD FAILED; exit 1; }}
BOOMCPP_ITER_STATS=1 ./build/eval_merged_check --bench-dir {CACHE_ROOT}/$b --check-all --max-cycles 200000 2>&1 | head -60
""")
    (p / "contract-check.sh").write_text(f"#!/bin/bash\ncd {p} && {py} loop/contract_check.py --root . --pinned pinned.json\n")
    for f in ("eval-local.sh", "profile.sh", "iterstats.sh", "contract-check.sh"): os.chmod(p / f, 0o755)
    if not (p / "NOTES.md").exists(): (p / "NOTES.md").write_text("(write three sentences here before you finish: what the optimization is, why it is exact, what it gained)\n")
    return {"ok": ok and not err, "build_log": log[-3000:], "fetch_log": err, "node_id": ray.get_runtime_context().get_node_id()}

@ChiaFunction(resources={CPP_RES: 0.01})
def read_workspace(ws: str) -> dict:
    p = Path(ws)
    return {"blob": pack_tree(p), "notes": (p / "NOTES.md").read_text() if (p / "NOTES.md").exists() else ""}

class PreflightTool(ChiaTool):
    """MCP tool on the workspace node: runs the official evaluation of the CURRENT workspace tree on the pool."""
    def setup(self, ws: str, base_ref, pinned: dict, g1: list[str], g2: list[str], tprogs: list[str], urls: dict, max_runs: int = 2):
        self.ws = ws; self.base_ref = base_ref; self.pinned = pinned; self.g1 = g1; self.g2 = g2; self.tprogs = tprogs; self.urls = urls
        self.max_runs = max_runs; self.runs = []; self._futs = None
        self.mcp.add_tool(self.preflight_start, name=f"{self.name}_preflight_start")
        self.mcp.add_tool(self.preflight_status, name=f"{self.name}_preflight_status")
    def preflight_start(self) -> str:
        """Start the official evaluation (contract, lockstep G1 on all training traces, standalone G2 on the holdout programs, timing T) of the workspace tree as it is now. Returns immediately; poll preflight_status. Limited runs per turn."""
        if self._futs is not None and len(_ready(self._futs["all"])) < len(self._futs["all"]): return "a preflight is still running; call preflight_status"
        if len(self.runs) >= self.max_runs: return f"preflight limit reached ({self.max_runs} per turn); finish the turn and the official evaluation will run"
        blob = pack_tree(Path(self.ws)); blob_ref = ray.put(blob)
        f1 = [g1_task.remote(self.base_ref, blob_ref, self.pinned, b, self.urls[b], G1_CAP) for b in self.g1]
        f2 = [g2_for(b).remote(self.base_ref, blob_ref, self.pinned, b, self.urls[b]) for b in self.g2]
        batches = [self.tprogs[i::3] for i in range(3)]
        f3 = [t_task.remote(self.base_ref, blob_ref, self.pinned, bl, {b: self.urls[b] for b in bl}, profile=False) for bl in batches if bl]
        self._futs = {"g1": f1, "g2": f2, "t": f3, "all": f1 + f2 + f3, "t0": time.time()}
        self.runs.append(time.time())
        return f"preflight {len(self.runs)}/{self.max_runs} started: {len(f1)} lockstep traces, {len(f2)} holdout programs, {len(self.tprogs)} timed programs. Poll preflight_status (expect 10-25 minutes; nodes build the tree first)."
    def preflight_status(self) -> str:
        """Progress and results of the running/last preflight."""
        if self._futs is None: return "no preflight started"
        F = self._futs; done = _ready(F["all"])
        if len(done) < len(F["all"]):
            parts = [f"{len(_ready(F[k]))}/{len(F[k])} {k}" for k in ("g1", "g2", "t")]
            fails = []
            for f in done:
                try:
                    r = ray.get(f)
                    if "rows" in r: fails += [f"T {x['bench']}: {x.get('error') or 'cycles ' + str(x.get('cycles')) + ' vs rtl ' + str(x.get('rtl_cycles'))}" for x in r["rows"] if not x.get("ok")][:3]
                    elif not r.get("ok"): fails.append(f"{r.get('bench')}: {r.get('where') or r.get('error') or ('cycles %s vs rtl %s exit %s' % (r.get('cycles'), r.get('rtl_cycles'), r.get('exit')))}")
                except Exception as e: fails.append(f"task error: {str(e)[:200]}")
            return f"running {(time.time()-F['t0'])/60:.1f} min: " + ", ".join(parts) + (("; failures so far: " + "; ".join(fails[:6])) if fails else "; no failures so far")
        r1 = ray.get(F["g1"]); r2 = ray.get(F["g2"]); r3 = ray.get(F["t"]); rows = [x for r in r3 for x in r["rows"]]
        good = [x["cyc_s"] for x in rows if x.get("ok")]
        contract = next((r["contract"] for r in r1 + r2 + r3 if isinstance(r, dict) and r.get("contract")), {"ok": False, "problems": ["no contract result"]})
        s = {"build_ok": not any(r.get("error") == "build failed" for r in r1 + r2), "build_log": next((r["build"]["log"] for r in r1 if r.get("build") and not r["build"]["ok"]), ""), "contract": contract,
             "g1": {"ok": all(r.get("ok") for r in r1), "cap": G1_CAP, "traces": len(r1), "matched": sum(1 for r in r1 if r.get("ok")), "fails": [{k: r.get(k) for k in ("bench", "where", "matched", "cycles", "detail", "error")} for r in r1 if not r.get("ok")][:5]},
             "g2": {"ok": all(r.get("ok") for r in r2), "programs": len(r2), "passed": sum(1 for r in r2 if r.get("ok")), "fails": [{k: r.get(k) for k in ("bench", "cycles", "rtl_cycles", "finished", "exit", "error")} for r in r2 if not r.get("ok")][:5]},
             "t": {"mean_cyc_s": (sum(good) / len(good)) if good and len(good) == len(rows) else 0.0, "programs": len(rows), "passed": len(good), "rows": rows}}
        return f"preflight finished in {(time.time()-F['t0'])/60:.1f} min\n" + summarize(s)

# ------------------------------------------------------------------ DB helpers (LoopDB + accepted flag)
def open_db() -> LoopDB:
    SPEED_DIR.mkdir(parents=True, exist_ok=True); db = LoopDB(SPEED_DIR / "loop.db")
    cols = {r[1] for r in db.con.execute("pragma table_info(entries)")}
    with db.con:
        if "accepted" not in cols: db.con.execute("ALTER TABLE entries ADD COLUMN accepted INTEGER DEFAULT 0")
        if "score_json" not in cols: db.con.execute("ALTER TABLE entries ADD COLUMN score_json TEXT")
    return db

def reserve_iteration(db: LoopDB) -> int:
    """Atomically hand out the next iteration number (whole-mode turns and module-mode merges run as separate jobs on one DB)."""
    with db.con:
        db.con.execute("CREATE TABLE IF NOT EXISTS counters (name TEXT PRIMARY KEY, value INTEGER)")
        db.con.execute("INSERT OR IGNORE INTO counters VALUES ('iteration', (SELECT COALESCE(MAX(iteration), 0) FROM entries))")
        db.con.execute("UPDATE counters SET value = MAX(value, (SELECT COALESCE(MAX(iteration), 0) FROM entries)) + 1 WHERE name='iteration'")
        return db.con.execute("SELECT value FROM counters WHERE name='iteration'").fetchone()[0]

def best_accepted(db: LoopDB):
    return db.con.execute("SELECT * FROM entries WHERE accepted=1 ORDER BY cycles_per_second DESC, iteration DESC LIMIT 1").fetchone()

def speed_history(db: LoopDB) -> str:
    """Summary table of every turn, then each turn's full notes (what it changed, why it is exact, what it tried and
    rejected), so an agent never repeats a dead end and can build on earlier reasoning."""
    rows = db.con.execute("SELECT iteration, entry_id, parent_id, accepted, build_ok, traces_matched, traces_total, cycles_per_second, changes_summary, score_json FROM entries ORDER BY iteration").fetchall()
    if not rows: return "(none)"
    out = ["iter  entry         parent        result    G1 traces  G2 progs  mean cyc/s"]
    for r in rows:
        s = json.loads(r["score_json"] or "{}"); g2 = s.get("g2", {})
        res = "ACCEPTED" if r["accepted"] else ("rejected" if r["build_ok"] else "BUILD FAIL")
        if r["accepted"] and "g1_full" not in s: res = "ACCEPTED*"          # * = full-length confirmation still running
        if not r["accepted"] and s.get("g1_full", {}).get("ok") is False: res = "DEMOTED"
        out.append(f"{r['iteration']:>4}  {r['entry_id']:<12}  {str(r['parent_id'] or '-'):<12}  {res:<9} {r['traces_matched']:>3}/{r['traces_total']:<3}   {g2.get('passed', 0):>3}/{g2.get('programs', 0):<3}   {int(r['cycles_per_second'] or 0):>9,}")
    out.append("\nFull notes per turn (the agent's own NOTES.md and summary; 'rejected' turns include why):")
    for r in rows:
        s = json.loads(r["score_json"] or "{}")
        why = "" if r["accepted"] else ("  REJECTED because: " + summarize(s) if s else "  BUILD FAILED")
        out.append(f"\n### iter {r['iteration']} ({r['entry_id']}, {int(r['cycles_per_second'] or 0):,} cyc/s){why}\n{(r['changes_summary'] or '').strip()}")
    return "\n".join(out)

def record(db: LoopDB, it: int, parent, blob: bytes, score: dict, notes: str, accepted: bool, llm_session: str = "", target: float = 0) -> str:
    g1 = score["g1"]; t = score["t"]
    eid = db.insert(module_id="speed", iteration=it, parent_id=parent["entry_id"] if parent else None, model_name=MODEL_ID, source_diff="", source_blob=base64.b64encode(blob).decode(),
                    build_ok=int(score["build_ok"]), build_log=score.get("build_log", "")[-4000:], matched_cycles=g1.get("matched_cycles", 0), cycles_total=g1.get("cycles", 0), traces_matched=g1["matched"], traces_total=g1["traces"],
                    cycles_per_second=t["mean_cyc_s"], per_trace=t["rows"], holdout_json=score["g2"], frozen=int(accepted and target and t["mean_cyc_s"] >= target), changes_summary=notes[-1500:], llm_session=llm_session)
    with db.con: db.con.execute("UPDATE entries SET accepted=?, score_json=? WHERE entry_id=?", (int(accepted), json.dumps(score), eid))
    return eid

def snapshot(it: int, eid: str, blob: bytes, score: dict, notes: str, log):
    d = SNAPSHOT_DIR / f"{it:03d}_{eid}"; d.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:gz") as tf: tf.extractall(d / "tree")
    (d / "NOTES.md").write_text(notes); (d / "score.json").write_text(json.dumps(score, indent=1))
    (d / "SNAPSHOT.md").write_text(f"# speed loop entry {eid} (iteration {it})\nmean {score['t']['mean_cyc_s']:,.0f} cyc/s over {score['t']['programs']} training programs; G1 {score['g1']['matched']}/{score['g1']['traces']}; G2 {score['g2']['passed']}/{score['g2']['programs']}.\n\n## Agent's note\n{notes}\n\nThe `tree/` directory holds the editable part of the boomcpp tree (kernel, harness, tools, modules, tests, docs, Makefile); overlay it on the boomcpp checkout to rebuild.\n")
    log(f"[speed] snapshot -> {d}")

# ------------------------------------------------------------------ full-length confirmation of accepted entries (background)
_confirms: list = []     # (entry_id, iteration, futures, t0)
def start_confirmation(db: LoopDB, eid: str, it: int, base_ref, blob: bytes, pinned: dict, g1: list[str], urls: dict, log):
    blob_ref = ray.put(blob)
    _confirms.append((eid, it, [g1_task.remote(base_ref, blob_ref, pinned, b, urls[b], 0) for b in g1], time.time()))
    log(f"[speed] full-length lockstep confirmation of {eid} started in the background ({len(g1)} traces)")

def poll_confirmations(db: LoopDB, log, wait: bool = False) -> None:
    """Record finished confirmations; a failure demotes the entry (accepted=0) so the lineage falls back to the previous best."""
    for c in list(_confirms):
        eid, it, futs, t0 = c
        if wait: ray.get(futs)
        elif len(_ready(futs)) < len(futs): continue
        r1 = ray.get(futs); fails = [r for r in r1 if not r.get("ok")]
        row = db.con.execute("SELECT score_json FROM entries WHERE entry_id=?", (eid,)).fetchone(); sj = json.loads(row["score_json"] or "{}") if row else {}
        sj["g1_full"] = {"ok": not fails, "traces": len(r1), "matched": len(r1) - len(fails), "wall": time.time() - t0, "fails": [{k: r.get(k) for k in ("bench", "where", "matched", "cycles", "detail")} for r in fails][:5]}
        with db.con: db.con.execute("UPDATE entries SET score_json=?, accepted=? WHERE entry_id=?", (json.dumps(sj), 0 if fails else 1, eid))
        _confirms.remove(c)
        if fails: log(f"[speed] CONFIRMATION FAILED for {eid} (iter {it}): {len(fails)} traces diverge past the gate cap, e.g. {fails[0]['bench']} at {fails[0].get('matched')} in {fails[0].get('where')}; entry demoted, lineage falls back to {(best_accepted(db) or {'entry_id': 'NOTHING'})['entry_id']}")
        else: log(f"[speed] confirmed {eid} (iter {it}): all {len(r1)} traces exact at full length [{(time.time()-t0)/60:.1f} min]")

# ------------------------------------------------------------------ the turn
@ray.remote(resources={CPP_RES: CPP_NODE - 0.5})
class NodeHold:
    """Holds (almost) a whole cpp node for the manager's lifetime: the agent node.  Turn actors/tasks pin here with tokens."""
    def node(self) -> str: return ray.get_runtime_context().get_node_id()


def tree_files(blob: bytes) -> dict:
    out = {}
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:gz") as tf:
        for ti in tf.getmembers():
            if ti.isfile(): out[ti.name] = tf.extractfile(ti).read()
    return out

def rebase_tree(old_parent: bytes, turn: bytes, new_best: bytes) -> tuple[bytes, list[str]]:
    """Apply the files a turn changed (relative to its parent) on top of a newer best tree.  Returns (blob, changed paths)."""
    import tempfile
    a, b, c = tree_files(old_parent), tree_files(turn), tree_files(new_best)
    changed = sorted(set(k for k in set(a) | set(b) if a.get(k) != b.get(k)))
    with tempfile.TemporaryDirectory() as td:
        d = Path(td)
        with tarfile.open(fileobj=io.BytesIO(new_best), mode="r:gz") as tf: tf.extractall(d)
        for k in changed:
            if k in b: (d / k).parent.mkdir(parents=True, exist_ok=True); (d / k).write_bytes(b[k])
            elif (d / k).exists(): (d / k).unlink()
        return pack_tree(d), changed

def reconcile_best(db: LoopDB, it: int, eid: str, parent, parent_blob: bytes, result_blob: bytes, score: dict, notes: str, base_ref, pinned: dict, g1: list[str], g2: list[str], tprogs: list[str], urls: dict, log, target: float, what: str) -> None:
    """The lineage moved while a turn or merge ran (whole-tree turns and module merges share one DB).  Two cases:
         - the interim best is faster than this result: re-apply this result's changes (vs its parent) onto the interim best;
         - this result is the new best: forward-port the interim best's changes (vs this result's parent) onto this result,
           otherwise accepted module merges are silently orphaned (iter 23 on 2026-10-08 dropped the TAGE and iregfile merges).
       Either way the combination is evaluated and recorded as its own iteration, accepted only when exact and faster than both."""
    cur = best_accepted(db)
    if not parent or cur is None or cur["entry_id"] in (eid, parent["entry_id"]): return
    cur_blob = base64.b64decode(cur["source_blob"]); mine = score["t"]["mean_cyc_s"]
    if cur["cycles_per_second"] > mine:
        rb, changed = rebase_tree(parent_blob, result_blob, cur_blob); base = cur; floor = cur["cycles_per_second"]
        log(f"[speed] {what}: best moved to {cur['entry_id']} ({cur['cycles_per_second']:,.0f}) meanwhile; rebasing its {len(changed)} changed files onto it: {', '.join(changed[:8])}{' ...' if len(changed) > 8 else ''}")
        tag = f"rebase of {what} ({eid}) onto {cur['entry_id']}"
    else:
        rb, changed = rebase_tree(parent_blob, cur_blob, result_blob); base = {"entry_id": eid, "cycles_per_second": mine, "source_blob": base64.b64encode(result_blob).decode()}; floor = mine
        if not changed: return
        log(f"[speed] {what}: interim best {cur['entry_id']} ({cur['cycles_per_second']:,.0f}) landed meanwhile; forward-porting its {len(changed)} changed files onto the new best: {', '.join(changed[:8])}{' ...' if len(changed) > 8 else ''}")
        tag = f"forward-port of {cur['entry_id']} onto {what} ({eid})"
    try:
        rs = eval_with_retry(base_ref, rb, pinned, g1, g2, tprogs, urls, log)
        ok = rs["accepted_shape"] and rs["t"]["mean_cyc_s"] > floor
        it2 = reserve_iteration(db); eid2 = record(db, it2, base, rb, rs, f"{tag}: " + notes, ok, "", target)
        d2 = SPEED_DIR / f"iter{it2}"; d2.mkdir(parents=True, exist_ok=True); (d2 / "score.json").write_text(json.dumps(rs, indent=1)); (d2 / "tree.tar.gz").write_bytes(rb)
        log(f"[speed] iter {it2} -> {eid2}: {'ACCEPTED' if ok else 'rejected'} mean {rs['t']['mean_cyc_s']:,.0f} cyc/s ({tag}; floor {floor:,.0f})" + ("" if rs["accepted_shape"] else "  NOT EXACT: " + summarize(rs)))
        if ok: snapshot(it2, eid2, rb, rs, notes, log); start_confirmation(db, eid2, it2, base_ref, rb, pinned, g1, urls, log)
    except Exception: log(f"[speed] {tag} failed: {traceback.format_exc()[-600:]}")

def advice_block(it: int, log) -> str:
    """Optional human advice rendered into one turn's prompt (added 2026-10-07).  Sources, all optional:
         BOOMCPP_SPEED_ADVICE (env)              standing advice, every turn
         <SPEED_DIR>/advice.md                   next turn only: consumed (moved to iter<N>/advice.md)
         <SPEED_DIR>/advice_iter<N>.md           that iteration only
       Returns "" when none is set, so the prompt section disappears entirely."""
    import shutil
    parts = []
    env = os.environ.get("BOOMCPP_SPEED_ADVICE", "").strip()
    if env: parts.append(env)
    once = SPEED_DIR / "advice.md"
    if once.exists():
        txt = once.read_text().strip()
        d = SPEED_DIR / f"iter{it}"; d.mkdir(parents=True, exist_ok=True); shutil.move(str(once), str(d / "advice.md"))
        if txt: parts.append(txt)
    tgt = SPEED_DIR / f"advice_iter{it}.md"
    if tgt.exists():
        txt = tgt.read_text().strip()
        if txt: parts.append(txt)
    if not parts: return ""
    text = "\n\n".join(parts)
    log(f"[speed] iter {it}: advice rendered into the prompt ({len(text)} chars): {text[:160]!r}")
    return "## Advice for this turn (from the people running the loop)\n" + text + "\n\n"

def eval_with_retry(base_ref, blob, pinned, g1, g2, tprogs, urls, log, tries: int = 2) -> dict:
    """official_eval with one retry: a transient task failure must not throw away an agent turn."""
    for k in range(tries):
        try: return official_eval(base_ref, blob, pinned, g1, g2, tprogs, urls, log, profile=True)
        except Exception:
            if k + 1 == tries: raise
            log(f"[speed] official eval failed, retrying once: {traceback.format_exc()[-600:]}")

def run_turn(it: int, db: LoopDB, base_ref, base_bytes: bytes, pinned: dict, s3, g1: list[str], g2: list[str], tprogs: list[str], prompt_tpl: str, log, metrics, target: float, agent_node: str) -> None:
    t_turn = time.time()
    parent = best_accepted(db)
    blob = base64.b64decode(parent["source_blob"]) if parent else seed_tree()
    pscore = json.loads(parent["score_json"]) if parent else {}
    ws = f"{WS_ROOT}/iter{it}"
    smoke = [b for b in g1 if b in tprogs][:3]
    # staged timing programs: the first three plus the LONGEST one (corpus rtl_cycles), so ./profile.sh and the agent's own
    # A/B runs have a program long enough to profile (the short ones gave gprof a few dozen samples)
    def _rtl_cycles(b):
        try: return M.corpus()["benches"][b].get("rtl_cycles", 0)
        except Exception: return 0
    timing = tprogs[:3] + [b for b in [max(tprogs, key=_rtl_cycles)] if b not in tprogs[:3]]
    urls = presigned_all(s3, sorted(set(g1) | set(g2) | set(tprogs)))
    log(f"[speed] iter {it}: parent={parent['entry_id'] if parent else 'seed'} ({(parent['cycles_per_second'] if parent else 0):,.0f} cyc/s)")
    # The agent node is reserved for the manager's lifetime by NodeHold (see main); everything for this turn is pinned
    # there with token-sized reservations, so no evaluation task ever lands on it and the agent's local timing is quiet.
    pin = NodeAffinitySchedulingStrategy(node_id=agent_node, soft=False)
    log(f"[speed] iter {it}: preparing {ws} on agent node {agent_node[:12]}")
    prep = get(prepare_speed_workspace.options(resources={CPP_RES: 0.1}, scheduling_strategy=pin).chia_remote(ws, base_ref, blob, pinned, urls, smoke, timing))   # full URL map: the agent may fetch any G1/G2/T bench (e.g. a ckpt window trace) with harness/fetch_bench.py --urls-json urls.json
    if not prep["ok"]: log(f"[speed] workspace prep failed: {prep['fetch_log'][-400:]} {prep['build_log'][-1200:]}"); return
    # 270 s < the claude CLI's 300 s MCP idle abort: the server returns an error before the client gives up, so a long
    # command can never wedge the single-threaded tool actor (turn 1 lost 25 min that way); long jobs go to the background.
    bash = make_tool_with_retry(lambda: M.WorkspaceBash(name=f"ws_bash_speed_{it}", work_dir=ws, timeout_seconds=270, task_options={"resources": {CPP_RES: 0.1}, "scheduling_strategy": pin}), f"iter {it} bash tool", log)
    n_mod = sum(1 for m in M.manifest().values() if m['role'] in ('loop', 'parent'))
    prompt = prompt_tpl.format(iteration=it, workspace=ws, n_modules=n_mod, n_smoke=len(smoke), n_timing=len(timing), n_g1=len(g1), n_g2=len(g2), n_t=len(tprogs), max_preflight=MAX_PREFLIGHT, g1_cap=f"{G1_CAP:,}", cache=CACHE_ROOT, python=sys.executable, advice=advice_block(it, log),
                               profile=(pscore.get("profile") or "(none recorded)")[:6000], iterstats=(pscore.get("iterstats") or "(none recorded)")[:3000], history=speed_history(db),
                               parent_block=(f"entry {parent['entry_id']}: mean {parent['cycles_per_second']:,.0f} cyc/s; G1 {parent['traces_matched']}/{parent['traces_total']}; note: {parent['changes_summary']}" if parent else "the seed tree (variant v2b)"))
    pre = make_tool_with_retry(lambda: PreflightTool(f"preflight_{it}", ws, base_ref, pinned, g1, g2, tprogs, urls, MAX_PREFLIGHT, task_options={"resources": {CPP_RES: 0.1}, "scheduling_strategy": pin}), f"iter {it} preflight tool", log)
    llm = ClaudeCodeLLM(model=MODEL_ID, timeout_seconds=4 * 3600, logging_name=f"boomcpp-speed-{it}", projects_cwd=None, extra_cli_args=["--effort", EFFORT])
    (SPEED_DIR / f"iter{it}").mkdir(parents=True, exist_ok=True); (SPEED_DIR / f"iter{it}" / "prompt.md").write_text(prompt)
    summary = ""; llm_log = ""; t_llm = time.time(); rate_limited = False
    try:
        cli = prompt_with_auth_retry(llm, prompt, [bash, pre], log, "[speed]")
        llm_log = cli.stream_result or ""; summary = (cli.result or "")[-3000:]
        if not getattr(cli, "success", True): log(f"[speed] agent run failed on every CLI attempt (rc={cli.returncode}): {(cli.stderr or '')[-400:]!r}")
    except Exception as e:
        if M.hold_rate_limited(e, log): rate_limited = True; log("[speed] turn abandoned (rate limit); retrying later")
        else: log(f"[speed] LLM turn failed: {type(e).__name__}: {str(e)[:300]}")
    llm_s = time.time() - t_llm
    for tool in (bash, pre):
        try: tool.stop()
        except Exception as e: log(f"[speed] tool stop failed: {e}")
    (SPEED_DIR / f"iter{it}" / "llm.log").write_text(llm_log)
    if rate_limited: time.sleep(600); return
    wsr = get(read_workspace.options(scheduling_strategy=pin).chia_remote(ws))
    notes = wsr["notes"].strip()
    if "==SUMMARY==" in summary: notes = notes + "\n\n" + summary.split("==SUMMARY==", 1)[1].strip()
    (SPEED_DIR / f"iter{it}" / "tree.tar.gz").write_bytes(wsr["blob"]); (SPEED_DIR / f"iter{it}" / "notes.md").write_text(notes)   # recoverable: --reeval {it}
    score = eval_with_retry(base_ref, wsr["blob"], pinned, g1, g2, tprogs, urls, log)
    better = score["accepted_shape"] and (not parent or score["t"]["mean_cyc_s"] > parent["cycles_per_second"])
    eid = record(db, it, parent, wsr["blob"], score, notes, better, getattr(llm, "_session_id", "") or "", target)
    (SPEED_DIR / f"iter{it}" / "score.json").write_text(json.dumps(score, indent=1))
    log(f"[speed] iter {it} -> {eid}: {'ACCEPTED' if better else 'rejected'} mean {score['t']['mean_cyc_s']:,.0f} cyc/s (parent {(parent['cycles_per_second'] if parent else 0):,.0f}) [llm {llm_s/60:.1f} min, turn {(time.time()-t_turn)/60:.1f} min]")
    if better: snapshot(it, eid, wsr["blob"], score, notes, log); start_confirmation(db, eid, it, base_ref, wsr["blob"], pinned, g1, urls, log)
    if better and parent: reconcile_best(db, it, eid, parent, blob, wsr["blob"], score, notes, base_ref, pinned, g1, g2, tprogs, urls, log, target, f"iter {it}")
    if metrics is not None:
        metrics.log_scalar("speed/mean_cyc_s", score["t"]["mean_cyc_s"], step=it); metrics.log_scalar("speed/best_cyc_s", (best_accepted(db) or {"cycles_per_second": 0})["cycles_per_second"], step=it)
        metrics.log_scalar("speed/accepted", float(better), step=it); metrics.log_scalar("speed/g1_matched", score["g1"]["matched"], step=it); metrics.log_scalar("speed/g2_passed", score["g2"]["passed"], step=it)
        metrics.log_scalar("speed/llm_seconds", llm_s, step=it); metrics.log_scalar("speed/turn_seconds", time.time() - t_turn, step=it); metrics.log_scalar("speed/eval_seconds", score["eval_seconds"], step=it); metrics.flush()


# ================================================================== module mode
def module_namespace(mid: str) -> str: return "m_" + mid.replace(".", "_")

def module_rank(profile: str, candidates: list[str]) -> list[str]:
    """Candidates ordered by gprof self-seconds attributed to their namespace in the parent's profile (unknown last)."""
    cost = {m: 0.0 for m in candidates}
    for line in (profile or "").splitlines():
        parts = line.split()
        if len(parts) < 7: continue
        try: self_s = float(parts[2])
        except ValueError: continue
        name = parts[-1] if "::" in parts[-1] else line[line.find(parts[6]):]
        for m in candidates:
            if name.startswith(module_namespace(m) + "::"): cost[m] += self_s
    return sorted(candidates, key=lambda m: -cost[m])

def module_profile_lines(profile: str, mid: str) -> str:
    ns = module_namespace(mid) + "::"
    lines = [l for l in (profile or "").splitlines() if ns in l]
    return "\n".join(lines[:40]) if lines else "(no lines of this module in the parent's profile: it is cheap in the whole-simulator profile, or inlined)"

def overlay_module(tree_blob: bytes, mid: str, module_json: str) -> bytes:
    """New tree blob = tree_blob with modules/<mid>/ replaced by the module dir in module_json (pack_module_dir format)."""
    import tempfile, shutil
    with tempfile.TemporaryDirectory() as td:
        d = Path(td)
        with tarfile.open(fileobj=io.BytesIO(tree_blob), mode="r:gz") as tf: tf.extractall(d)
        shutil.rmtree(d / "modules" / mid, ignore_errors=True); unpack_module_dir(module_json, d / "modules" / mid)
        return pack_tree(d)

def _module_eval_cmd(tree: Path, mid: str, trace: Path, jobs: int = 2) -> list[str]:
    return [sys.executable, str(tree / "loop/evaluate.py"), "--module", mid, "--traces", str(trace), "--build-dir", str(tree / "build"), "--jobs", str(jobs), "--window", "6"]

SCORE_RE = re.compile(r"SCORE module=\S+ matched=(\d+)/(\d+) traces=(\d+)/(\d+) (\d+) cyc/s")

def _module_eval(tree: Path, mid: str, trace: Path, lock_dir: Path) -> dict:
    """Build (cached per tree dir, flock-serialized) and replay one trace with the module alone.  Returns matched/total/cyc_s."""
    import fcntl, subprocess
    lock_dir.mkdir(parents=True, exist_ok=True)
    with open(lock_dir / (hashlib.sha256(str(tree).encode()).hexdigest()[:12] + f"_{mid}.lock"), "w") as lk:
        fcntl.flock(lk, fcntl.LOCK_EX)
        if not (tree / "build" / f"eval_{mid}").exists():
            subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "zstandard", "pyyaml"], capture_output=True, text=True)
            env = dict(os.environ, ZSTD_DIR=_zstd_dir(tree))
            r = subprocess.run(_module_eval_cmd(tree, mid, trace, 4) + ["--max-cycles", "1"], capture_output=True, text=True, timeout=1800, cwd=tree, env=env)
            if not (tree / "build" / f"eval_{mid}").exists(): return {"ok": False, "error": "module build failed: " + (r.stdout + r.stderr)[-1500:]}
    exe = tree / "build" / f"eval_{mid}"; js = tree / "build" / f"eval_{mid}_{trace.parent.name}.json"
    t0 = time.time(); r = subprocess.run([str(exe), "--json", str(js), "--quiet", str(trace)], capture_output=True, text=True, timeout=3600, cwd=tree); wall = time.time() - t0
    if not js.exists(): return {"ok": False, "error": "eval produced no json: " + (r.stdout + r.stderr)[-800:]}
    j = json.loads(js.read_text()); pt = (j.get("per_trace") or [{}])[0]
    cs = float(j.get("cycles_per_second") or 0) or ((pt.get("cycles", 0) / wall) if wall > 0 else 0.0)     # the binary's own timing excludes process start-up
    return {"ok": bool(pt.get("ok")), "matched": pt.get("matched", 0), "cycles": pt.get("cycles", 0), "cyc_s": cs, "wall": wall, "ports": pt.get("first_mismatch_ports", [])}

def _ensure_tree(base: bytes, blob: bytes, root: str) -> Path:
    """Extract base+blob (editable overlay) once per blob hash under root/; no build.  Pinned files restored."""
    import fcntl
    h = hashlib.sha256(hashlib.sha256(base).digest() + blob).hexdigest()[:16]
    Path(root).mkdir(parents=True, exist_ok=True); d = Path(root) / h
    with open(Path(root) / f"{h}.lock", "w") as lk:
        fcntl.flock(lk, fcntl.LOCK_EX)
        if not (d / "EXTRACT_OK").exists():
            _extract(base, blob, d, None); _overlay_pinned(base, d); (d / "EXTRACT_OK").write_text("1")
    return d

@ray.remote(resources={CPP_RES: 1})
def m_task(base, cand_blob: bytes, parent_blob: bytes, mid: str, trace_id: str, bench: str, urls: dict) -> dict:
    """Paired module check: replay one training trace with the candidate and the parent model, back to back on the same core."""
    cand = _ensure_tree(base, cand_blob, MOD_BUILD_ROOT); par = _ensure_tree(base, parent_blob, MOD_BUILD_ROOT)
    u = cand / f"urls_{bench}.json"; u.write_text(json.dumps({bench: urls}))
    err = _fetch(cand, u, [bench], ["run.json", f"{trace_id}.bct"], optional=())
    trace = Path(f"{CACHE_ROOT}/{bench}/{trace_id}.bct")
    if not trace.exists(): return {"bench": bench, "ok": False, "error": "fetch: " + err[-300:]}
    c = _module_eval(cand, mid, trace, Path(MOD_BUILD_ROOT) / "locks")
    if not c.get("ok"): return {"bench": bench, "ok": False, "error": c.get("error") or f"MISMATCH at {c.get('matched')}/{c.get('cycles')} ports {c.get('ports')}", **{k: c.get(k) for k in ("matched", "cycles", "ports")}}
    p = _module_eval(par, mid, trace, Path(MOD_BUILD_ROOT) / "locks")
    c2 = _module_eval(cand, mid, trace, Path(MOD_BUILD_ROOT) / "locks")        # second candidate run: the pair (parent, cand) adjacent in time
    cand_cs = max(c["cyc_s"], c2["cyc_s"]); par_cs = p.get("cyc_s", 0.0)
    return {"bench": bench, "ok": True, "cycles": c["cycles"], "cand_cyc_s": cand_cs, "parent_cyc_s": par_cs, "speedup": (cand_cs / par_cs) if par_cs > 0 else 0.0}

def module_official_eval(base_ref, cand_blob: bytes, parent_blob: bytes, mid: str, trace_id: str, g1: list[str], smoke: list[str], urls: dict, pinned: dict, log) -> dict:
    """Module gate: every training trace exact with the module alone (paired speedup), plus stitched smoke lockstep on all modules."""
    t0 = time.time(); cref = ray.put(cand_blob); pref = ray.put(parent_blob)
    fm = [m_task.remote(base_ref, cref, pref, mid, trace_id, b, urls[b]) for b in g1]
    fs = [g1_task.remote(base_ref, cref, pinned, b, urls[b], min(G1_CAP, 300_000)) for b in smoke]
    rm = ray.get(fm); rs = ray.get(fs)
    good = [r for r in rm if r.get("ok")]; sp = [r["speedup"] for r in good if r.get("speedup")]
    import statistics
    speedup = statistics.geometric_mean(sp) if sp and len(good) == len(rm) else 0.0
    return {"module": mid, "exact": len(good) == len(rm), "traces": len(rm), "matched": len(good), "speedup": speedup,
            "fails": [{k: r.get(k) for k in ("bench", "error", "matched", "cycles")} for r in rm if not r.get("ok")][:5],
            "stitched_ok": all(r.get("ok") for r in rs), "stitched_fails": [{k: r.get(k) for k in ("bench", "where", "matched", "detail", "error")} for r in rs if not r.get("ok")][:3],
            "contract": next((r.get("contract") for r in rs if r.get("contract")), None),
            "per_trace": [{k: r.get(k) for k in ("bench", "cycles", "cand_cyc_s", "parent_cyc_s", "speedup")} for r in good], "eval_seconds": time.time() - t0}

def summarize_module(s: dict) -> str:
    out = [f"module lockstep: {s['matched']}/{s['traces']} training traces exact" + ("" if s["exact"] else "; FAILS: " + "; ".join(f"{f['bench']}: {f['error']}" for f in s["fails"])),
           f"paired speedup (geometric mean over traces): {s['speedup']:.3f}x" if s["exact"] else "speedup: n/a (not exact)",
           "stitched smoke: " + ("OK (all modules exact with your module in the tree)" if s["stitched_ok"] else "FAIL: " + "; ".join(f"{f['bench']}: {f.get('where') or f.get('error')} {str(f.get('detail') or '')[:200]}" for f in s["stitched_fails"]))]
    if s.get("contract") and not s["contract"].get("ok"): out.append("CONTRACT FAIL: " + "; ".join(s["contract"]["problems"][:5]))
    if s["exact"] and s["per_trace"]:
        slow = sorted(s["per_trace"], key=lambda r: r["speedup"])[:4]
        out.append("lowest per-trace speedups: " + ", ".join(f"{r['bench']} {r['speedup']:.2f}x" for r in slow))
    return "\n".join(out)

@ChiaFunction(resources={CPP_RES: 4})
def prepare_module_workspace(ws: str, base: bytes, blob: bytes, pinned: dict, mid: str, module: str, trace_id: str, urls: dict, smoke: list[str], stitched_bench: str) -> dict:
    import subprocess, shutil
    _prune_workspaces(os.path.dirname(ws.rstrip("/")), ws, "mod_r*", 12)   # module turns run concurrently: only old ones
    p = Path(ws); _extract(base, blob, p, pinned); _extract(base, blob, p / ".parent", None)
    (p / "urls.json").write_text(json.dumps(urls))
    subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "zstandard", "pyyaml"], capture_output=True, text=True)
    err = _fetch(p, p / "urls.json", smoke, ["run.json", f"{trace_id}.bct"], optional=()) + _fetch(p, p / "urls.json", [stitched_bench], bench_files())
    z = _zstd_dir(p); (p / "zstd_dir.txt").write_text(z); py = sys.executable
    traces = [f"{CACHE_ROOT}/{b}/{trace_id}.bct" for b in smoke]
    (p / "train_traces.txt").write_text("\n".join(traces) + "\n"); (p / "smoke_benches.txt").write_text("\n".join(smoke) + "\n")
    env = dict(os.environ, ZSTD_DIR=z)
    r1 = subprocess.run(_module_eval_cmd(p, mid, Path(traces[0]), 4) + ["--max-cycles", "1"], capture_output=True, text=True, cwd=p, env=env)
    r2 = subprocess.run(_module_eval_cmd(p / ".parent", mid, Path(traces[0]), 4) + ["--max-cycles", "1"], capture_output=True, text=True, cwd=p / ".parent", env=env)
    ok = (p / "build" / f"eval_{mid}").exists() and (p / ".parent/build" / f"eval_{mid}").exists()
    (p / "eval-local.sh").write_text(f"""#!/bin/bash
# build + replay the smoke traces with YOUR model and with the PARENT model; prints MATCH/MISMATCH per trace and the paired speedup
cd {p}; export ZSTD_DIR={z}
{py} loop/evaluate.py --module {mid} --traces $(cat train_traces.txt) --build-dir build --jobs 4 --window 6 2>&1 | grep -vE "^\\s*$" | tail -40 > build/eval-local.out; cat build/eval-local.out
grep -q "^SCORE module=" build/eval-local.out || {{ echo "BUILD/EVAL FAILED"; exit 1; }}
me=$(grep "^SCORE module=" build/eval-local.out | sed -E 's/.* ([0-9]+) cyc\\/s.*/\\1/'); ok=$(grep "^SCORE module=" build/eval-local.out | sed -E 's/.*traces=([0-9]+)\\/([0-9]+).*/\\1 \\2/')
par=$(cd .parent && {py} loop/evaluate.py --module {mid} --traces $(cat ../train_traces.txt) --build-dir build --jobs 4 2>/dev/null | grep "^SCORE module=" | sed -E 's/.* ([0-9]+) cyc\\/s.*/\\1/')
me2=$({py} loop/evaluate.py --module {mid} --traces $(cat train_traces.txt) --build-dir build --jobs 4 2>/dev/null | grep "^SCORE module=" | sed -E 's/.* ([0-9]+) cyc\\/s.*/\\1/')
{py} -c "a=max($me,$me2); b=$par; t=\\"$ok\\".split(); print(f'SPEEDUP {{a/b:.3f}}x  (you {{a:,}} cyc/s, parent {{b:,}} cyc/s)  exact={{\\"yes\\" if t[0]==t[1] else \\"NO\\"}} ({{t[0]}}/{{t[1]}} smoke traces)')"
""")
    (p / "profile-module.sh").write_text(f"""#!/bin/bash
# gprof flat profile of your model replaying one smoke trace.  usage: ./profile-module.sh [bench]
cd {p}; b=${{1:-{smoke[0]}}}; export ZSTD_DIR={z}
make B=build/prof PY={py} ZSTD_DIR={z} MODULE={module} MODEL_T=$(grep -oE "struct [A-Za-z_0-9]*Model\\b" modules/{mid}/model.hh | head -1 | cut -d' ' -f2) CXXFLAGS="-O2 -pg -fno-omit-frame-pointer -std=c++20 -I. -Ibuild/prof -I{z}/include" build/prof/{module}_ports.hh build/prof/eval_{mid} >/dev/null 2>&1 || {{ echo BUILD FAILED; exit 1; }}
./build/prof/eval_{mid} --quiet {CACHE_ROOT}/$b/{trace_id}.bct >/dev/null 2>&1; gprof -b -p build/prof/eval_{mid} gmon.out | head -45
""")
    (p / "stitched-check.sh").write_text(f"""#!/bin/bash
# whole-simulator build with your module + lockstep check of one smoke bench on ALL modules (first 300k cycles)
cd {p}; make PY={py} ZSTD_DIR={z} -j8 ports_all check_bin > build/stitched.build.log 2>&1 || {{ echo "STITCHED BUILD FAILED:"; grep -E "error" build/stitched.build.log | head -15; exit 1; }}
./build/eval_merged_check --bench-dir {CACHE_ROOT}/{stitched_bench} --check-all --max-cycles 300000 2>&1 | head -12
""")
    (p / "contract-check.sh").write_text(f"#!/bin/bash\ncd {p} && {py} loop/contract_check.py --root . --pinned pinned.json && diff -rq .parent/kernel kernel >/dev/null && diff -rq .parent/harness harness >/dev/null && diff -rq .parent/tools tools >/dev/null && diff -q .parent/Makefile Makefile >/dev/null && echo 'only modules/{mid} differs from the parent: OK' || {{ echo 'FILES OUTSIDE modules/{mid} WERE CHANGED (they will be discarded)'; exit 1; }}\n")
    for f in ("eval-local.sh", "profile-module.sh", "stitched-check.sh", "contract-check.sh"): os.chmod(p / f, 0o755)
    (p / "NOTES.md").write_text("(three sentences before you finish: what you changed, why it is exact, what it gained)\n")
    return {"ok": ok and not err, "build_log": ((r1.stdout + r1.stderr)[-1500:] if not ok else ""), "fetch_log": err, "node_id": ray.get_runtime_context().get_node_id()}

@ChiaFunction(resources={CPP_RES: 0.01})
def read_module_workspace(ws: str, mid: str) -> dict:
    p = Path(ws)
    return {"module_json": pack_module_dir(p / "modules" / mid), "notes": (p / "NOTES.md").read_text() if (p / "NOTES.md").exists() else ""}

class ModulePreflightTool(ChiaTool):
    def setup(self, ws: str, base_ref, parent_blob: bytes, pinned: dict, mid: str, trace_id: str, g1: list[str], smoke: list[str], urls: dict, max_runs: int = 2):
        self.ws = ws; self.base_ref = base_ref; self.parent_blob = parent_blob; self.pinned = pinned; self.mid = mid; self.trace_id = trace_id
        self.g1 = g1; self.smoke = smoke; self.urls = urls; self.max_runs = max_runs; self.runs = []; self.last = None
        self.mcp.add_tool(self.preflight_start, name=f"{self.name}_preflight_start")
        self.mcp.add_tool(self.preflight_status, name=f"{self.name}_preflight_status")
    def preflight_start(self) -> str:
        """Start the official module evaluation of the workspace as it is now: all training traces with your module alone (exactness + paired speedup vs the parent) and the stitched smoke check. Returns immediately; poll preflight_status."""
        if self.last is not None and not self.last.done(): return "a preflight is still running; call preflight_status"
        if len(self.runs) >= self.max_runs: return f"preflight limit reached ({self.max_runs} per turn); finish the turn and the official evaluation will run"
        from concurrent.futures import ThreadPoolExecutor
        cand = overlay_module(self.parent_blob, self.mid, pack_module_dir(Path(self.ws) / "modules" / self.mid))
        self._ex = ThreadPoolExecutor(1); self.t0 = time.time()
        self.last = self._ex.submit(module_official_eval, self.base_ref, cand, self.parent_blob, self.mid, self.trace_id, self.g1, self.smoke, self.urls, self.pinned, lambda m: None)
        self.runs.append(time.time())
        return f"preflight {len(self.runs)}/{self.max_runs} started: {len(self.g1)} module traces (paired with the parent) + stitched smoke on {len(self.smoke)} benches. Poll preflight_status (3 to 8 minutes)."
    def preflight_status(self) -> str:
        """Progress/result of the running or last preflight."""
        if self.last is None: return "no preflight started"
        if not self.last.done(): return f"running {(time.time()-self.t0)/60:.1f} min"
        try: s = self.last.result()
        except Exception as e: return f"preflight failed: {str(e)[-600:]}"
        return f"preflight finished in {s['eval_seconds']/60:.1f} min\n" + summarize_module(s)

def module_history(db: LoopDB, mid: str) -> str:
    rows = db.con.execute("SELECT round, entry_id, exact, stitched_ok, speedup, merged, notes FROM module_turns WHERE module_id=? ORDER BY round", (mid,)).fetchall()
    if not rows: return "(none)"
    return "\n".join(f"round {r['round']} ({r['entry_id']}): {'exact' if r['exact'] else 'NOT EXACT'}, stitched {'ok' if r['stitched_ok'] else 'FAIL'}, speedup {r['speedup']:.3f}x, {'MERGED' if r['merged'] else 'not merged'}\n{(r['notes'] or '').strip()}" for r in rows)

def ensure_module_table(db: LoopDB):
    with db.con: db.con.execute("CREATE TABLE IF NOT EXISTS module_turns (entry_id TEXT PRIMARY KEY, round INTEGER, module_id TEXT, parent_entry TEXT, created TEXT, exact INTEGER, stitched_ok INTEGER, speedup REAL, merged INTEGER, module_json TEXT, notes TEXT, score_json TEXT)")

_LLM_HEALTH = {"t": 0.0, "good": []}
_LLM_SICK: dict = {}     # node id -> unix time until which prompts avoid it (empty agent results: rate limit surfaced as a result, etc.)

@ray.remote(num_cpus=0)
def _llm_creds_ok() -> bool:
    """Runs inside an LLM container: are the claude CLI's OAuth tokens present?  (2026-10-08: one container's tokens were wiped and
    Ray kept routing prompts there because its slots were always free, every turn dying at the first API call.)"""
    import json, os
    try:
        d = json.load(open(os.path.expanduser("~/.claude/.credentials.json"))).get("claudeAiOauth", {})
        return bool(d.get("accessToken")) and bool(d.get("refreshToken"))
    except Exception:
        return True   # unknown layout: do not exclude

def healthy_llm_nodes(log) -> list[str]:
    """Node ids of the llm nodes whose credentials look usable; probed every 10 minutes."""
    if time.time() - _LLM_HEALTH["t"] < 600 and _LLM_HEALTH["good"]: return _LLM_HEALTH["good"]
    good, bad = [], []
    for n in ray.nodes():
        if not n.get("Alive") or not n.get("Resources", {}).get("llm"): continue
        try: ok = ray.get(_llm_creds_ok.options(scheduling_strategy=NodeAffinitySchedulingStrategy(node_id=n["NodeID"], soft=False)).remote(), timeout=120)
        except Exception as e: log(f"[speed] credential probe of llm node {n['NodeID'][:8]} failed ({type(e).__name__}); keeping it"); ok = True
        (good if ok else bad).append(n["NodeID"])
    if bad: log(f"[speed] llm nodes with unusable claude credentials, excluded from prompts: {', '.join(b[:8] for b in bad)} (re-login in that container fixes it)")
    _LLM_HEALTH.update(t=time.time(), good=good); return good

def pick_llm_node(log) -> str | None:
    """A healthy llm node, preferring one with a free llm slot right now."""
    now = time.time(); good = [n for n in healthy_llm_nodes(log) if M._held.get(n, 0) <= now and _LLM_SICK.get(n, 0) <= now]
    if not good: return None
    try:
        from ray._private.state import available_resources_per_node
        avail = available_resources_per_node()
    except Exception: avail = {}
    import random
    return max(good, key=lambda nid: (avail.get(nid, {}).get("llm", 0.0), random.random()))

def prompt_with_auth_retry(llm, prompt: str, tools: list, log, tag: str, tries: int = 3):
    """llm.prompt on an llm slot.  An AuthenticationError is retried on a fresh slot instead of losing the turn: on 2026-10-08 one of
    the six LLM containers had its OAuth credentials wiped (empty tokens in ~/.claude/.credentials.json) and every turn that landed
    there died at its first API call ("Failed to authenticate: OAuth session expired and could not be refreshed")."""
    for k in range(tries):
        nid = pick_llm_node(log); opts = {"resources": {"llm": 1.0}}
        if nid: opts["scheduling_strategy"] = NodeAffinitySchedulingStrategy(node_id=nid, soft=True)
        try: cli = get(llm.prompt.options(**opts).chia_remote(llm, prompt, tools))
        except Exception as e:
            if "AuthenticationError" not in (type(e).__name__ + str(e)[:600]) or k == tries - 1: raise
            log(f"{tag} LLM slot failed to authenticate; retrying on another slot in 30 s ({k + 1}/{tries - 1}): {str(e)[:160]!r}"); time.sleep(30); continue
        # chia classifies the CLI's "Failed to authenticate" as an unknown error, retries it on the SAME node and hands back
        # success=False with an empty result: resubmit, which lands on another llm slot with high probability
        if (cli.stream_result or cli.result) or k == tries - 1: return cli
        # empty transcript: wiped credentials, or a rate limit the CLI reported as a message instead of an error.  Avoid the node for
        # 15 minutes and resubmit elsewhere
        if nid: _LLM_SICK[nid] = time.time() + 900
        log(f"{tag} empty agent result (success={getattr(cli, 'success', None)}, rc={cli.returncode}) on llm node {(nid or '?')[:8]}; avoiding it for 15 min and resubmitting in 30 s ({k + 1}/{tries - 1})"); time.sleep(30)

def make_tool_with_retry(factory, what: str, log, tries: int = int(os.environ.get("BOOMCPP_TOOL_RETRIES", "6")), wait: int = int(os.environ.get("BOOMCPP_TOOL_RETRY_WAIT", "30"))):
    """Create a ChiaTool actor, retrying on the cluster's transient actor-RPC failures (HTTP 502 from the actor proxy under
    load made 15 of 19 module turns crash at tool creation, 2026-10-08)."""
    for k in range(tries):
        try: return factory()
        except Exception as e:
            name = type(e).__name__
            if k == tries - 1 or not any(s in name for s in ("ActorUnavailable", "RayActorError", "ActorDied", "RpcError")): raise
            log(f"[speed] {what}: {name} on attempt {k + 1}/{tries}; retrying in {wait}s"); time.sleep(wait)

def module_advice_block(mid: str, rnd: int, log) -> str:
    """Advice for module-mode agents: BOOMCPP_SPEED_MODULE_ADVICE (env) and/or <SPEED_DIR>/advice_modules.md (every module
    turn while the file exists; remove it to stop).  Rendered as a prompt section only when non-empty."""
    parts = [p for p in (os.environ.get("BOOMCPP_SPEED_MODULE_ADVICE", "").strip(),) if p]
    f = SPEED_DIR / "advice_modules.md"
    if f.exists():
        txt = f.read_text().strip()
        if txt: parts.append(txt)
    if not parts: return ""
    text = "\n\n".join(parts).replace("{module_id}", mid)
    log(f"[speed/mod {mid}] round {rnd}: advice rendered into the prompt ({len(text)} chars)")
    return "## Advice for this turn (from the people running the loop)\n" + text + "\n\n"

def run_module_turn(rnd: int, mid: str, db: LoopDB, parent, base_ref, pinned: dict, g1: list[str], tprogs: list[str], urls: dict, prompt_tpl: str, log) -> dict | None:
    """One agent turn on one module.  Returns the module result dict (with module_json) or None."""
    import uuid
    db = open_db(); ensure_module_table(db)      # sqlite connections are per thread: module turns run in a thread pool
    man = M.manifest()[mid]; module = man["module"]; trace_id = man.get("trace_module", mid)
    parent_blob = base64.b64decode(parent["source_blob"]); pscore = json.loads(parent["score_json"] or "{}")
    ws = f"{WS_ROOT}/mod_r{rnd}_{mid}"; out = SPEED_DIR / "modules" / mid / f"round{rnd}"; out.mkdir(parents=True, exist_ok=True)
    smoke = [b for b in g1 if b in tprogs][:3] + [b for b in tprogs if b not in g1[:3]][3:6]; stitched = smoke[0]
    t0 = time.time(); log(f"[speed/mod {mid}] round {rnd}: preparing {ws}")
    prep = get(prepare_module_workspace.chia_remote(ws, base_ref, parent_blob, pinned, mid, module, trace_id, {b: urls[b] for b in smoke}, smoke, stitched))
    if not prep["ok"]: log(f"[speed/mod {mid}] workspace prep failed: {prep['fetch_log'][-300:]} {prep['build_log'][-800:]}"); return None
    pin = NodeAffinitySchedulingStrategy(node_id=prep["node_id"], soft=False)
    bash = make_tool_with_retry(lambda: M.WorkspaceBash(name=tool_name("ws_bash_mod", rnd, mid), work_dir=ws, timeout_seconds=270, task_options={"resources": {CPP_RES: 0.1}, "scheduling_strategy": pin}), f"mod {mid} bash tool", log)
    pre = make_tool_with_retry(lambda: ModulePreflightTool(tool_name("preflight_mod", rnd, mid), ws, base_ref, parent_blob, pinned, mid, trace_id, g1, smoke[:3], urls, MAX_PREFLIGHT, task_options={"resources": {CPP_RES: 0.1}, "scheduling_strategy": pin}), f"mod {mid} preflight tool", log)
    model_t = re.search(r"struct (\w+Model)\b", (Path(HERE) / "modules" / mid / "model.hh").read_text() if (HERE / "modules" / mid / "model.hh").exists() else "") 
    prompt = prompt_tpl.format(module_id=mid, module=module, model_t=(model_t.group(1) if model_t else f"{module}Model"), workspace=ws, n_g1=len(g1), max_preflight=MAX_PREFLIGHT, python=sys.executable,
                               profile=module_profile_lines(pscore.get("profile", ""), mid), history=module_history(db, mid), advice=module_advice_block(mid, rnd, log))
    (out / "prompt.md").write_text(prompt)
    llm = ClaudeCodeLLM(model=MODULE_MODEL, timeout_seconds=3 * 3600, logging_name=f"boomcpp-speed-mod-{mid}-{rnd}", projects_cwd=None, extra_cli_args=["--effort", MODULE_EFFORT])
    summary = ""; llm_log = ""; t_llm = time.time()
    try:
        cli = prompt_with_auth_retry(llm, prompt, [bash, pre], log, f"[speed/mod {mid}]")
        llm_log = cli.stream_result or ""; summary = (cli.result or "")[-3000:]
        if not getattr(cli, "success", True): log(f"[speed/mod {mid}] agent run failed on every CLI attempt (rc={cli.returncode}): {(cli.stderr or '')[-400:]!r}")
    except Exception as e:
        if M.hold_rate_limited(e, log): log(f"[speed/mod {mid}] rate limited; turn abandoned")
        else: log(f"[speed/mod {mid}] LLM turn failed: {type(e).__name__}: {str(e)[:300]}")
    finally:
        for tool in (bash, pre):
            try: tool.stop()
            except Exception as e: log(f"[speed/mod {mid}] tool stop failed: {e}")
    (out / "llm.log").write_text(llm_log)
    if not llm_log and not summary: log(f"[speed/mod {mid}] empty agent transcript; turn dropped (no DB row, module stays eligible)"); return None
    wsr = get(read_module_workspace.options(scheduling_strategy=pin).chia_remote(ws, mid))
    notes = wsr["notes"].strip() + (("\n\n" + summary.split("==SUMMARY==", 1)[1].strip()) if "==SUMMARY==" in summary else "")
    (out / "module.json").write_text(wsr["module_json"]); (out / "notes.md").write_text(notes)
    cand = overlay_module(parent_blob, mid, wsr["module_json"])
    s = module_official_eval(base_ref, cand, parent_blob, mid, trace_id, g1, smoke[:3], urls, pinned, log)
    (out / "score.json").write_text(json.dumps(s, indent=1))
    eid = uuid.uuid4().hex[:12]; good = s["exact"] and s["stitched_ok"] and s["speedup"] > 1.0 and (not s.get("contract") or s["contract"].get("ok"))
    with db.con: db.con.execute("INSERT INTO module_turns VALUES (?,?,?,?,?,?,?,?,?,?,?,?)", (eid, rnd, mid, parent["entry_id"], datetime.now().isoformat(timespec="seconds"), int(s["exact"]), int(s["stitched_ok"]), s["speedup"], 0, wsr["module_json"], notes, json.dumps({k: v for k, v in s.items() if k != "per_trace"})))
    log(f"[speed/mod {mid}] round {rnd} -> {eid}: {'CANDIDATE' if good else 'rejected'} exact={s['exact']} stitched={s['stitched_ok']} speedup {s['speedup']:.3f}x [llm {(time.time()-t_llm)/60:.1f} min, turn {(time.time()-t0)/60:.1f} min]")
    if not good: return None
    return {"entry_id": eid, "module_id": mid, "module_json": wsr["module_json"], "speedup": s["speedup"], "notes": notes}

def merge_module_results(rnd: int, results: list[dict], db: LoopDB, base_ref, pinned: dict, g1: list[str], g2: list[str], tprogs: list[str], urls: dict, log, target: float) -> None:
    """Overlay the accepted module results on the current best tree and officially evaluate: all at once first, then one at a time if that fails."""
    def attempt(subset: list[dict]) -> bool:
        parent = best_accepted(db); blob = base64.b64decode(parent["source_blob"])
        for r in subset: blob = overlay_module(blob, r["module_id"], r["module_json"])
        names = ", ".join(r["module_id"] for r in subset)
        log(f"[speed/merge] round {rnd}: evaluating parent {parent['entry_id']} + modules [{names}]")
        score = eval_with_retry(base_ref, blob, pinned, g1, g2, tprogs, urls, log)
        better = score["accepted_shape"] and score["t"]["mean_cyc_s"] > parent["cycles_per_second"]
        notes = f"module round {rnd}: merged {names}.\n\n" + "\n\n".join(f"### {r['module_id']} (module speedup {r['speedup']:.2f}x)\n{r['notes']}" for r in subset)
        it = reserve_iteration(db); eid = record(db, it, parent, blob, score, notes, better, "", target)
        d = SPEED_DIR / f"iter{it}"; d.mkdir(parents=True, exist_ok=True); (d / "score.json").write_text(json.dumps(score, indent=1)); (d / "tree.tar.gz").write_bytes(blob); (d / "notes.md").write_text(notes)
        log(f"[speed/merge] iter {it} -> {eid}: {'ACCEPTED' if better else 'rejected'} mean {score['t']['mean_cyc_s']:,.0f} cyc/s (parent {parent['cycles_per_second']:,.0f}) [{names}]" + ("" if score["accepted_shape"] else "  NOT EXACT: " + summarize(score)[:300]))
        if better:
            snapshot(it, eid, blob, score, notes, log); start_confirmation(db, eid, it, base_ref, blob, pinned, g1, urls, log)
            with db.con: db.con.executemany("UPDATE module_turns SET merged=1 WHERE entry_id=?", [(r["entry_id"],) for r in subset])
            reconcile_best(db, it, eid, parent, base64.b64decode(parent["source_blob"]), blob, score, notes, base_ref, pinned, g1, g2, tprogs, urls, log, target, f"merge iter {it}")
        return better
    if not results: log(f"[speed/merge] round {rnd}: no module candidates to merge"); return
    if attempt(results) or len(results) == 1: return
    log(f"[speed/merge] round {rnd}: combined merge not accepted; trying modules one at a time (best speedup first)")
    for r in sorted(results, key=lambda r: -r["speedup"]): attempt([r])

def run_module_round(rnd: int, mods: list[str], db: LoopDB, base_ref, pinned: dict, s3, g1: list[str], g2: list[str], tprogs: list[str], prompt_tpl: str, log, target: float, fanout: int) -> None:
    from concurrent.futures import ThreadPoolExecutor
    parent = best_accepted(db); urls = presigned_all(s3, sorted(set(g1) | set(g2) | set(tprogs)))
    log(f"[speed] module round {rnd}: parent {parent['entry_id']} ({parent['cycles_per_second']:,.0f} cyc/s); modules: {', '.join(mods)} ({fanout} at a time, model {MODULE_MODEL} effort {MODULE_EFFORT})")
    stagger = float(os.environ.get("BOOMCPP_MODULE_STAGGER", "40"))   # seconds between module-turn starts: 47 at once made the
    # cluster's gRPC proxy return 502s while creating the tool actors (15 of the first 19 turns crashed, 2026-10-08 00:05)
    def one(args):
        i, mid = args
        time.sleep(i * stagger)
        try: return run_module_turn(rnd, mid, db, parent, base_ref, pinned, g1, tprogs, urls, prompt_tpl, log)
        except Exception: log(f"[speed/mod {mid}] turn crashed: {traceback.format_exc()[-800:]}"); return None
    with ThreadPoolExecutor(max_workers=fanout) as ex: results = [r for r in ex.map(one, enumerate(mods)) if r]
    # candidates from earlier (interrupted) rounds on the same parent that were never merged: carry them into this merge
    seen = {r["module_id"] for r in results}
    for row in db.con.execute("SELECT entry_id, module_id, module_json, speedup, notes FROM module_turns WHERE parent_entry=? AND merged=0 AND exact=1 AND stitched_ok=1 AND speedup>1.0", (parent["entry_id"],)).fetchall():
        if row["module_id"] not in seen:
            results.append({"entry_id": row["entry_id"], "module_id": row["module_id"], "module_json": row["module_json"], "speedup": row["speedup"], "notes": row["notes"] or ""}); seen.add(row["module_id"])
            log(f"[speed] module round {rnd}: carrying over unmerged candidate {row['module_id']} {row['speedup']:.3f}x from an earlier round")
    log(f"[speed] module round {rnd}: {len(results)}/{len(mods)} module candidates exact and faster: " + ", ".join(f"{r['module_id']} {r['speedup']:.2f}x" for r in results))
    merge_module_results(rnd, results, db, base_ref, pinned, g1, g2, tprogs, urls, log, target)

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["whole", "modules"], default="whole", help="whole: one agent (Fable) edits the whole tree per turn; modules: several agents (Opus) each optimize one module's internals, merged per round")
    ap.add_argument("--modules", nargs="*", default=None, help="modules mode: manifest ids to work on (default: all role=loop leaves, ranked by the parent's profile)")
    ap.add_argument("--fanout", type=int, default=5, help="modules mode: concurrent module agents per round")
    ap.add_argument("--rounds", type=int, default=3, help="modules mode: rounds (each round = fanout modules in parallel, then one merge)")
    ap.add_argument("--since", default=None, help="modules mode: skip modules with a module turn recorded at/after this ISO time (default: any recorded turn)")
    ap.add_argument("--max-turns", type=int, default=40)
    ap.add_argument("--target", type=float, default=200_000, help="stop once the accepted mean cyc/s reaches this (not shown to the agent)")
    ap.add_argument("--seed-only", action="store_true", help="evaluate and record the seed tree, then exit")
    ap.add_argument("--reeval", type=int, default=None, help="officially evaluate and record loops/speed/iterN/tree.tar.gz (a turn whose eval crashed), then continue the loop")
    ap.add_argument("--graft", help="dir of files to overlay onto the best accepted tree (relative paths), evaluate and accept within --graft-tol; then exit")
    ap.add_argument("--graft-tol", type=float, default=0.95, help="accept a graft when exact and its mean cyc/s >= tol * parent's")
    ap.add_argument("--graft-note", default="", help="note recorded with the grafted entry")
    ap.add_argument("--graft-adopt", action="store_true", help="when the graft is exact and within --graft-tol, record it at the parent's speed (measured value kept in the notes) so it becomes the lineage head: for output-only or portability changes whose timed code is identical")
    ap.add_argument("--train-groups", nargs="*", default=["ubench_seed", "ubench_generated", "ubench_moved_from_val", "ckpt"])
    ap.add_argument("--holdout-groups", nargs="*", default=["holdout_suite", "val_suite", "ckpt"])   # ckpt: the 2 holdout windows run standalone in G2 (harness has checkpoint support)
    a = ap.parse_args()
    g1 = M.benches("train", False, a.train_groups)                                   # lockstep: every training trace incl. ckpt windows
    tprogs = M.benches("train", True, [g for g in a.train_groups if g != "ckpt"])      # timed: training programs that run standalone
    g2 = M.benches("holdout", False, a.holdout_groups)                                # standalone holdout programs incl. ckpt windows (run_soc reads the ROI from run.json)
    import boto3; s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    ray.init(address=os.environ.get("RAY_ADDRESS", "auto"), log_to_driver=False, runtime_env=M.RUNTIME_ENV)
    base_bytes = M.tree_tarball(); base_ref = ray.put(base_bytes); pinned = pinned_manifest(HERE)
    SPEED_DIR.mkdir(parents=True, exist_ok=True); (SPEED_DIR / "pinned.json").write_text(json.dumps(pinned, indent=1))
    db = open_db(); prompt_tpl = (HERE / "loop/prompts/speed_turn.md").read_text()
    metrics = MetricsLogger.from_config({"backend": "tensorboard", "log_dir": str(LOOPS_DIR / "metrics")})
    logf = open(SPEED_DIR / "manager.log", "a")
    def log(msg):
        line = f"{datetime.now().strftime('%H:%M:%S')} {msg}"; print(line, flush=True); logf.write(line + "\n"); logf.flush()
    log(f"[speed] G1 {len(g1)} traces, G2 {len(g2)} programs, T {len(tprogs)} programs; model {MODEL_ID} effort {EFFORT}; target {a.target:,.0f} cyc/s")
    agent_node = None
    if a.mode == "whole" and not a.graft:   # a graft only evaluates: holding a node would starve a concurrently running manager (02:48, 2026-10-08)
        hold = NodeHold.remote(); agent_node = ray.get(hold.node.remote(), timeout=1800)     # before any evaluation task is launched
        log(f"[speed] agent node reserved: {agent_node[:12]} (held for the whole run)")
    if best_accepted(db) is None:
        log("[speed] no accepted entry yet: evaluating the seed tree (iteration 0)")
        blob = seed_tree(); urls = presigned_all(s3, sorted(set(g1) | set(g2) | set(tprogs)))
        score = official_eval(base_ref, blob, pinned, g1, g2, tprogs, urls, log, profile=True)
        eid = record(db, 0, None, blob, score, f"seed: the frozen {M.CONFIG or 'medium'} module models on the {'overlay tree ' + M.TREE_OVERLAY if M.TREE_OVERLAY else 'repo tree (v2b evaluation variant)'}.", score["accepted_shape"], "", a.target)
        (SPEED_DIR / "iter0").mkdir(exist_ok=True); (SPEED_DIR / "iter0" / "score.json").write_text(json.dumps(score, indent=1))
        log(f"[speed] seed -> {eid}: {'ACCEPTED' if score['accepted_shape'] else 'NOT EXACT: ' + summarize(score)} mean {score['t']['mean_cyc_s']:,.0f} cyc/s")
        if not score["accepted_shape"]: return 1
        snapshot(0, eid, blob, score, "seed v2b", log); start_confirmation(db, eid, 0, base_ref, blob, pinned, g1, urls, log)
        if a.seed_only: poll_confirmations(db, log, wait=True); return 0 if best_accepted(db) else 1
    if a.seed_only: return 0
    for e in db.con.execute("SELECT entry_id, iteration, source_blob, score_json FROM entries WHERE accepted=1").fetchall():
        if "g1_full" not in json.loads(e["score_json"] or "{}") and e["entry_id"] not in {c[0] for c in _confirms}:   # the seed's was started just above
            log(f"[speed] accepted entry {e['entry_id']} has no full-length confirmation on record (manager restarted?): starting one")
            start_confirmation(db, e["entry_id"], e["iteration"], base_ref, base64.b64decode(e["source_blob"]), pinned, g1, presigned_all(s3, g1), log)
    if a.graft:
        # Graft files maintained outside the lineage (e.g. the harness model's checkpoint support) onto the best accepted tree:
        # overlay <graft dir>/<relative path> files, evaluate like a turn, accept when exact and within GRAFT_TOL of the parent.
        import shutil, tempfile
        parent = best_accepted(db); gd = Path(a.graft)
        files = sorted(str(p.relative_to(gd)) for p in gd.rglob("*") if p.is_file())
        tmp = Path(tempfile.mkdtemp(prefix="boomcpp_graft_"))
        with tarfile.open(fileobj=io.BytesIO(base64.b64decode(parent["source_blob"])), mode="r:gz") as tf: tf.extractall(tmp)
        for rel in files: (tmp / rel).parent.mkdir(parents=True, exist_ok=True); shutil.copy(gd / rel, tmp / rel)
        blob = pack_tree(tmp); shutil.rmtree(tmp, ignore_errors=True)
        it = reserve_iteration(db); d = SPEED_DIR / f"iter{it}"; d.mkdir(parents=True, exist_ok=True); (d / "tree.tar.gz").write_bytes(blob)
        notes = f"graft onto {parent['entry_id']}: " + ", ".join(files) + (f"\n{a.graft_note}" if a.graft_note else ""); (d / "notes.md").write_text(notes)
        urls = presigned_all(s3, sorted(set(g1) | set(g2) | set(tprogs)))
        log(f"[speed] grafting {len(files)} file(s) from {gd} onto {parent['entry_id']} ({parent['cycles_per_second']:,.0f} cyc/s) as iteration {it}: {', '.join(files)}")
        score = official_eval(base_ref, blob, pinned, g1, g2, tprogs, urls, log, profile=False)
        ok = score["accepted_shape"] and score["t"]["mean_cyc_s"] >= a.graft_tol * parent["cycles_per_second"]
        if ok and a.graft_adopt and score["t"]["mean_cyc_s"] < parent["cycles_per_second"]:
            measured = score["t"]["mean_cyc_s"]; score["t"]["mean_cyc_s"] = parent["cycles_per_second"]; score["t"]["graft_measured_cyc_s"] = measured
            notes += f"\nADOPTED at the parent's speed ({parent['cycles_per_second']:,.0f}); this graft measured {measured:,.0f} cyc/s (within tolerance {a.graft_tol}); the next turn re-measures."
            log(f"[speed] graft adopted at the parent's speed (measured {measured:,.0f} cyc/s)")
        eid = record(db, it, parent, blob, score, notes, ok, "", a.target)
        (d / "score.json").write_text(json.dumps(score, indent=1))
        log(f"[speed] iter {it} -> {eid}: {'ACCEPTED (graft)' if ok else 'graft REJECTED: ' + summarize(score)} mean {score['t']['mean_cyc_s']:,.0f} cyc/s (parent {parent['cycles_per_second']:,.0f}, tolerance {a.graft_tol:.2f})")
        if ok: snapshot(it, eid, blob, score, notes, log)
        # no background confirmation here: the entry is recorded without g1_full, so the next manager start launches it
        # ("no full-length confirmation on record") instead of this one-off job idling for an hour
        log(f"[speed] graft done; full-length confirmation is left to the next manager start"); return 0 if ok else 1
    if a.reeval is not None:
        it = a.reeval; d = SPEED_DIR / f"iter{it}"; blob = (d / "tree.tar.gz").read_bytes(); notes = (d / "notes.md").read_text() if (d / "notes.md").exists() else "(recovered turn)"
        parent = best_accepted(db); urls = presigned_all(s3, sorted(set(g1) | set(g2) | set(tprogs)))
        log(f"[speed] re-evaluating saved turn {it} ({len(blob)} bytes) against parent {parent['entry_id']} ({parent['cycles_per_second']:,.0f} cyc/s)")
        score = eval_with_retry(base_ref, blob, pinned, g1, g2, tprogs, urls, log)
        better = score["accepted_shape"] and score["t"]["mean_cyc_s"] > parent["cycles_per_second"]
        eid = record(db, it, parent, blob, score, notes, better, "", a.target)
        (d / "score.json").write_text(json.dumps(score, indent=1))
        log(f"[speed] iter {it} -> {eid}: {'ACCEPTED' if better else 'rejected'} mean {score['t']['mean_cyc_s']:,.0f} cyc/s (parent {parent['cycles_per_second']:,.0f}) [re-evaluated]")
        if better: snapshot(it, eid, blob, score, notes, log); start_confirmation(db, eid, it, base_ref, blob, pinned, g1, urls, log)
    if a.mode == "modules":
        ensure_module_table(db); mprompt = (HERE / "loop/prompts/speed_module_turn.md").read_text()
        leaves = [mid for mid, m in M.manifest().items() if m.get("role") == "loop"]
        for rnd in range(1, a.rounds + 1):
            poll_confirmations(db, log)
            best = best_accepted(db)
            if best is None: log("[speed] no accepted entry: stopping"); break
            if best["cycles_per_second"] >= a.target: log(f"[speed] target reached: {best['cycles_per_second']:,.0f} cyc/s"); break
            ranked = module_rank(json.loads(best["score_json"] or "{}").get("profile", ""), a.modules or leaves)
            # a module is "done" once it has had a turn in this campaign (any parent): rounds merge and move the parent, so
            # keying on the current parent alone re-ran the same modules every round (2026-10-08 01:20)
            since = a.since or "1970"
            done = {r["module_id"] for r in db.con.execute("SELECT module_id FROM module_turns WHERE created >= ?", (since,))}
            mods = [m for m in ranked if m not in done][:a.fanout]
            if not mods: log("[speed] every module has had a turn on the current parent; stopping"); break
            run_module_round(rnd, mods, db, base_ref, pinned, s3, g1, g2, tprogs, mprompt, log, a.target, a.fanout)
        poll_confirmations(db, log, wait=True)
        metrics.close(); log(f"[speed] module-mode manager done; best {(best_accepted(db) or {'cycles_per_second': 0})['cycles_per_second']:,.0f} cyc/s")
        return 0
    turns = 0
    while turns < a.max_turns:
        poll_confirmations(db, log)
        best = best_accepted(db)
        if best is None: log("[speed] no accepted entry left (seed failed full-length confirmation?): stopping; fix the base tree first"); break
        if best and best["cycles_per_second"] >= a.target: log(f"[speed] target reached: {best['cycles_per_second']:,.0f} cyc/s (entry {best['entry_id']})"); break
        it = reserve_iteration(db)
        try: run_turn(it, db, base_ref, base_bytes, pinned, s3, g1, g2, tprogs, prompt_tpl, log, metrics, a.target, agent_node)
        except Exception: log(f"[speed] turn {it} crashed: {traceback.format_exc()[-1200:]}")
        turns += 1
    poll_confirmations(db, log, wait=True)
    metrics.close(); log(f"[speed] manager done after {turns} turns; best {(best_accepted(db) or {'cycles_per_second': 0})['cycles_per_second']:,.0f} cyc/s")
    return 0

if __name__ == "__main__":
    sys.exit(main())
