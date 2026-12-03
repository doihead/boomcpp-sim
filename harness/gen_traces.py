#!/usr/bin/env python3
"""Golden trace generation: run the trace-enabled Verilator sim over the
corpus and store per-module .bct files.

  local mode   : python harness/gen_traces.py --local --bench CF1 EM1 [--jobs 12]
  cluster mode : chia job submit ... --working-dir boomcpp -- python harness/gen_traces.py --cluster --suite train

Each run produces <out>/<bench>/{<module id>.bct, run.json, sim.err, sim.log}.
run.json has the sampled cycle count, the harness marks (ROI_ARM/START/END for
checkpoint windows), RTL cycles/instret from the harness, and sha256 per .bct.
Checkpoint ELFs (optional) are fetched from s3://$BOOMCPP_CKPT_BUCKET through a
presigned URL made on the head (workers have no AWS credentials); outputs go
to S3 through presigned PUT URLs the same way.  Local mode writes to --out.
"""
from __future__ import annotations
import argparse, hashlib, json, os, re, shutil, stat, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent          # boomcpp/
CHIPYARD = Path(os.environ.get("BOOMCPP_CHIPYARD", HERE / "chipyard"))   # Chipyard checkout (branch chia-fast-sim-artifact)
SIM_DEFAULT = CHIPYARD / "sims/verilator/simulator-chipyard.harness-CkptMediumBoomV3HumanCommitLogTMAConfig-trace"
SPECS = HERE / "traces" / "specs"
CORPUS = HERE / "traces" / "corpus_v1.json"
OUT_DEFAULT = HERE / "traces" / "v1"
CKPT_BUCKET = os.environ.get("BOOMCPP_CKPT_BUCKET", "")   # optional: S3 bucket of checkpoint ELFs
ROI_START_PC = "8000052c"
MARK_RE = re.compile(r"ROI_(ARM|START|END) cycle=\s*(\d+)(?:\s+retired_after_arm=\s*(\d+))?")
CYC_RE = re.compile(r"after\s+(\d+)\s+simulation cycles")

ELF_DIR = Path(os.environ.get("BOOMCPP_BENCH_BIN", HERE / "benchmarks" / "bin"))   # <bench>.riscv for every corpus group but "ckpt"

_CKPT_KEYS: dict = {}
def ckpt_key(name: str) -> str:
    """Resolve a checkpoint's S3 key by listing its bench prefix (layout:
    <bench>_s-ref/chipyard-rocket-mem64g/sets/<set>/<name>.fesvr.elf)."""
    if not _CKPT_KEYS:
        import boto3
        s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
        for page in s3.get_paginator("list_objects_v2").paginate(Bucket=CKPT_BUCKET):
            for o in page.get("Contents", []):
                if o["Key"].endswith(".fesvr.elf"): _CKPT_KEYS[Path(o["Key"]).name[:-len(".fesvr.elf")]] = o["Key"]
    if name not in _CKPT_KEYS: raise SystemExit(f"checkpoint {name} not found in s3://{CKPT_BUCKET}")
    return _CKPT_KEYS[name]

def corpus_items(corpus: dict, suite: str | None, benches: list[str] | None):
    """Yield (bench, kind, elf_path_or_s3key, split)."""
    for split in ("train", "holdout"):
        if suite and suite != split: continue
        for group, names in corpus[split].items():
            for n in names:
                if benches and n not in benches: continue
                if group == "ckpt":
                    yield n, "ckpt", ckpt_key(n), split
                else:
                    yield n, "ubench", str(ELF_DIR / f"{n}.riscv"), split

def sim_argv(sim: str, elf: str, kind: str, bct_dir: str, specs: str, max_cycles: int, only: str | None,
             warmup: int, roi: int) -> list[str]:
    argv = [sim, "+permissive", f"+max-cycles={max_cycles}", "+verbose", f"+bct_dir={bct_dir}", f"+bct_specs={specs}"]
    if only: argv.append(f"+bct_only={only}")
    if kind == "ckpt":
        argv += [f"+roi_start_pc={ROI_START_PC}", f"+roi_skip={warmup}", f"+roi_insts={roi}", "+dump-tma-counters"]
    argv += [f"+loadmem={elf}", "+permissive-off", elf]
    return argv

def run_one(sim: str, elf: str, kind: str, out: Path, specs: str, max_cycles: int, only: str | None,
            warmup: int, roi: int, timeout_s: int, env: dict | None = None) -> dict:
    out.mkdir(parents=True, exist_ok=True)
    for f in out.glob("*.bct"): f.unlink()
    argv = sim_argv(sim, elf, kind, str(out), specs, max_cycles, only, warmup, roi)
    t0 = time.time(); res = {"argv": argv, "kind": kind}
    try:
        with open(out / "sim.log", "w") as lo, open(out / "sim.err", "w") as le:
            p = subprocess.run(argv, cwd=out, stdin=subprocess.DEVNULL, stdout=lo, stderr=le, timeout=timeout_s, env=env)
        res["rc"] = p.returncode; res["timed_out"] = False
    except subprocess.TimeoutExpired:
        res["rc"] = -9; res["timed_out"] = True
    res["wall_s"] = round(time.time() - t0, 1)
    err = (out / "sim.err").read_text(errors="replace")
    res["passed"] = "*** PASSED ***" in err
    res["marks"] = {m[1].lower() + "_cycle": int(m[2]) for m in MARK_RE.finditer(err)}
    res["marks"].update({m[1].lower() + "_retired": int(m[3]) for m in MARK_RE.finditer(err) if m[3]})
    m = CYC_RE.search(err); res["harness_cycles"] = int(m[1]) if m else None
    bl = [l for l in err.splitlines() if l.startswith("[bct]")]; res["bct_log"] = bl[-5:]
    rj = out / "run.json"
    info = json.loads(rj.read_text()) if rj.exists() else {}
    files = {}
    import struct as _st
    for f in sorted(out.glob("*.bct")):
        h = hashlib.sha256(); 
        with f.open("rb") as fh:
            for chunk in iter(lambda: fh.read(1 << 24), b""): h.update(chunk)
        files[f.name] = {"bytes": f.stat().st_size, "sha256": h.hexdigest()}
        try:   # header: "BCT1", u32 record_bytes, u64 n_cycles (docs/trace_format.md); the sampler wrote exactly one record per core cycle
            with f.open("rb") as fh: magic, rb, nc = _st.unpack("<4sIQ", fh.read(16))
            files[f.name].update(record_bytes=rb, cycles=nc, header_ok=(magic == b"BCT1"))
        except Exception as e: files[f.name].update(header_ok=False, header_error=str(e)[:100])
    info.update(result=res, files=files, elf=os.path.basename(elf), finished=time.strftime("%Y-%m-%dT%H:%M:%S"))
    rj.write_text(json.dumps(info, indent=1))
    res["sampled_cycles"] = info.get("cycles"); res["n_files"] = len(files)
    res["bytes"] = sum(v["bytes"] for v in files.values())
    return res

def trace_bench(name: str, kind: str, elf_url: str | None, elf_bytes: bytes | None, sim: bytes, sim_libs: dict,
                specs: dict, put_urls: dict, max_cycles: int, only: str | None, warmup: int, roi: int, timeout_s: int,
                roi_start_pc: str | None = None) -> dict:
    """Worker body: run the trace simulator on one bench and upload its outputs (presigned PUTs).  Used by
    main_cluster() and by pipeline/run_pipeline.py."""
    import urllib.request, socket
    global ROI_START_PC
    if roi_start_pc: ROI_START_PC = roi_start_pc
    work = Path(f"/home/ray/boomcpp_traces/{name}"); shutil.rmtree(work, ignore_errors=True); work.mkdir(parents=True)
    try:
        simp = work / "simulator"; simp.write_bytes(sim); simp.chmod(simp.stat().st_mode | stat.S_IEXEC)
        libdir = work / "lib"; libdir.mkdir()
        for fn, c in sim_libs.items(): (libdir / fn).write_bytes(c)
        sd = work / "specs"; sd.mkdir()
        for fn, c in specs.items(): (sd / fn).write_text(c)
        elf = work / ("ckpt.elf" if kind == "ckpt" else "bench.riscv")
        if elf_url:
            with urllib.request.urlopen(elf_url, timeout=120) as r, elf.open("wb") as f: shutil.copyfileobj(r, f, 16 << 20)
        else: elf.write_bytes(elf_bytes)
        env = dict(os.environ); env["LD_LIBRARY_PATH"] = f"{libdir}:" + env.get("LD_LIBRARY_PATH", "")
        out = work / "out"
        r = run_one(str(simp), str(elf), kind, out, str(sd), max_cycles, only, warmup, roi, timeout_s, env)
        if kind != "ckpt": shutil.copyfile(elf, out / "bench.elf")      # the program travels with its traces (harness model + standalone runs)
        r["host"] = socket.gethostname(); up = {}
        for fn, url in put_urls.items():          # presigned PUT via urllib (containers have no curl / aws creds)
            f = out / fn
            if f.exists():
                try:
                    data = f.read_bytes()
                    req = urllib.request.Request(url, data=data, method="PUT", headers={"Content-Length": str(len(data)), "Content-Type": ""})  # empty: urllib's default type breaks the presigned signature
                    with urllib.request.urlopen(req, timeout=600) as resp: up[fn] = 0 if 200 <= resp.status < 300 else resp.status
                except Exception as e: up[fn] = f"{type(e).__name__}: {str(e)[:120]}"
        r["uploaded"] = up
        r["sim_err_tail"] = (out / "sim.err").read_text(errors="replace")[-20000:]
        r["files"] = json.loads((out / "run.json").read_text()).get("files", {}) if (out / "run.json").exists() else {}
        return r
    finally:
        shutil.rmtree(work, ignore_errors=True)

# ---------------------------------------------------------------- local mode
def main_local(args, corpus):
    import concurrent.futures as cf
    items = list(corpus_items(corpus, args.suite, args.bench))
    items = [it for it in items if it[1] == "ubench" or args.allow_ckpt_local]
    todo = [it for it in items if not (args.out / it[0] / "run.json").exists() or args.force]
    print(f"[traces] {len(items)} items, {len(todo)} to run, jobs={args.jobs}, sim={args.sim}", flush=True)
    env = dict(os.environ); env["LD_LIBRARY_PATH"] = f"{CHIPYARD}/.conda-env/lib:" + env.get("LD_LIBRARY_PATH", "")
    def job(it):
        name, kind, elf, split = it
        if kind == "ckpt":
            import boto3
            url = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1")).generate_presigned_url("get_object", Params={"Bucket": CKPT_BUCKET, "Key": elf}, ExpiresIn=86400)
            local = args.out / name / "ckpt.elf"; local.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(["curl", "-s", "-o", str(local), url], check=True); elf = str(local)
        r = run_one(str(args.sim), elf, kind, args.out / name, str(SPECS), args.max_cycles, args.only, args.warmup, args.roi, args.timeout_s, env)
        if kind == "ckpt": Path(elf).unlink(missing_ok=True)
        return name, r
    n_ok = n_bad = 0
    with cf.ThreadPoolExecutor(max_workers=args.jobs) as ex:
        for name, r in ex.map(job, todo):
            ok = r["passed"] and r["n_files"] > 0 and not r["timed_out"]
            n_ok += ok; n_bad += (not ok)
            print(f"[traces] {'ok ' if ok else 'BAD'} {name:50} cycles={r['sampled_cycles']} harness={r['harness_cycles']} files={r['n_files']} {r['bytes']/1e6:.1f}MB [{r['wall_s']}s] {r['bct_log'][-1] if r['bct_log'] else ''}", flush=True)
    print(f"[traces] done: {n_ok} ok, {n_bad} bad -> {args.out}")
    return 0 if n_bad == 0 else 1

# -------------------------------------------------------------- cluster mode
def main_cluster(args, corpus):
    import ray, boto3
    from chia.base.ChiaFunction import ChiaFunction
    s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    module_ids = [l.split()[0] for l in (SPECS / "bct_modules.txt").read_text().splitlines() if l.strip()]
    if args.only: module_ids = [m for m in module_ids if m in args.only.split(",")]
    specs = {p.name: p.read_text() for p in SPECS.glob("*") if p.is_file()}
    sim_bytes = Path(args.sim).read_bytes(); libs = {}
    for line in subprocess.run(["ldd", str(args.sim)], capture_output=True, text=True).stdout.splitlines():
        parts = line.split()
        if "=>" in parts and "conda-env" in line: libs[parts[0]] = Path(parts[2]).read_bytes()

    @ChiaFunction(resources={args.resource: float(args.resource_units)})
    def trace_task(*a, **k): return trace_bench(*a, **k)

    items = [it for it in corpus_items(corpus, args.suite, args.bench) if not (args.no_ckpt and it[1] == "ckpt")]
    args.out.mkdir(parents=True, exist_ok=True)
    todo = [it for it in items if not (args.out / it[0] / "result.json").exists() or args.force]
    if args.skip_existing_dir:   # benches already traced elsewhere (e.g. locally) and uploaded
        todo = [it for it in todo if not (Path(args.skip_existing_dir) / it[0] / "run.json").exists()]
    print(f"[traces] {len(items)} items, {len(todo)} to run; bucket s3://{args.bucket}/{args.prefix}", flush=True)
    ray.init(address=os.environ["RAY_ADDRESS"], log_to_driver=False)
    sim_ref = ray.put(sim_bytes); libs_ref = ray.put(libs); specs_ref = ray.put(specs)
    refs = {}
    for name, kind, elf, split in todo:
        url = None; eb = None; mem = 6 * 10**9
        if kind == "ckpt":
            sz = s3.head_object(Bucket=CKPT_BUCKET, Key=elf)["ContentLength"]; mem = int(sz + 3e9)
            url = s3.generate_presigned_url("get_object", Params={"Bucket": CKPT_BUCKET, "Key": elf}, ExpiresIn=7 * 86400)
        else: eb = Path(elf).read_bytes()
        puts = {fn: s3.generate_presigned_url("put_object", Params={"Bucket": args.bucket, "Key": f"{args.prefix}/{name}/{fn}"}, ExpiresIn=7 * 86400)
                for fn in [f"{m}.bct" for m in module_ids] + ["run.json", "sim.err", "sim.log"]}
        ref = trace_task.options(memory=mem).chia_remote(name, kind, url, eb, sim_ref, libs_ref, specs_ref, puts,
                                                         args.max_cycles, args.only, args.warmup, args.roi, args.timeout_s)
        refs[ref] = (name, kind, split)
    print(f"[traces] dispatched {len(refs)} tasks", flush=True)
    pending = list(refs); n_ok = n_bad = 0
    while pending:
        done, pending = ray.wait(pending, num_returns=1, timeout=600)
        for ref in done:
            name, kind, split = refs[ref]
            try: r = ray.get(ref)
            except Exception as e: r = {"error": f"{type(e).__name__}: {str(e)[:500]}", "passed": False, "n_files": 0, "timed_out": False, "wall_s": 0, "sampled_cycles": None, "harness_cycles": None, "bytes": 0, "bct_log": []}
            d = args.out / name; d.mkdir(parents=True, exist_ok=True)
            (d / "sim.err.tail").write_text(r.pop("sim_err_tail", ""))
            r.update(name=name, kind=kind, split=split, s3=f"s3://{args.bucket}/{args.prefix}/{name}/")
            (d / "result.json").write_text(json.dumps(r, indent=1))
            ok = r.get("passed") and r.get("n_files", 0) > 0 and not r.get("timed_out") and all(v == 0 for v in r.get("uploaded", {}).values())
            n_ok += bool(ok); n_bad += (not ok)
            print(f"[traces] {n_ok+n_bad}/{len(refs)} {'ok ' if ok else 'BAD'} {name:50} cycles={r.get('sampled_cycles')} files={r.get('n_files')} {r.get('bytes',0)/1e6:.1f}MB [{r.get('wall_s')}s] {r.get('error','')}", flush=True)
        if not done: print(f"[traces] {time.strftime('%H:%M:%S')} waiting: {len(pending)} pending", flush=True)
    print(f"[traces] done: {n_ok} ok, {n_bad} bad")
    return 0 if n_bad == 0 else 1

def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group(required=True); g.add_argument("--local", action="store_true"); g.add_argument("--cluster", action="store_true")
    ap.add_argument("--sim", type=Path, default=SIM_DEFAULT); ap.add_argument("--out", type=Path, default=OUT_DEFAULT)
    ap.add_argument("--corpus", type=Path, default=CORPUS); ap.add_argument("--suite", choices=["train", "holdout"])
    ap.add_argument("--bench", nargs="*"); ap.add_argument("--only", help="comma-separated module ids to tap (default all)")
    ap.add_argument("--jobs", type=int, default=12); ap.add_argument("--max-cycles", type=int, default=400_000_000)
    ap.add_argument("--warmup", type=int, default=2_000_000); ap.add_argument("--roi", type=int, default=1_000_000)
    ap.add_argument("--timeout-s", type=int, default=12 * 3600); ap.add_argument("--force", action="store_true")
    ap.add_argument("--allow-ckpt-local", action="store_true"); ap.add_argument("--no-ckpt", action="store_true", help="skip checkpoint windows")
    ap.add_argument("--bucket", default=os.environ.get("BOOMCPP_TRACE_BUCKET", "")); ap.add_argument("--prefix", default="boomcpp-traces/v1")
    ap.add_argument("--skip-existing-dir", default=None, help="cluster mode: skip benches with <dir>/<bench>/run.json")
    ap.add_argument("--resource", default="verilator_run", help="Ray resource for trace tasks (verilator_run on the alignment cluster, cpp on the boomcpp cluster)")
    ap.add_argument("--resource-units", default="1", help="units of --resource per task (cpp counts cores: use 1)")
    args = ap.parse_args()
    corpus = json.loads(args.corpus.read_text())
    return main_local(args, corpus) if args.local else main_cluster(args, corpus)

if __name__ == "__main__":
    sys.exit(main())
