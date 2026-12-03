#!/usr/bin/env python3
"""Golden-trace pipeline: Chipyard config -> module manifest, port specs, tapped Verilator simulator, per-module
golden traces on S3, corpus and bundle.  Deterministic chia job (no agent); every stage is skipped when its
outputs already exist, so a failed or interrupted run resumes.

  ray job submit --address http://<head>:<dashboard port> --no-wait --working-dir . \\
     --runtime-env-json '{"excludes": ["chipyard", "build", "loops", "traces/*.bct", "**/__pycache__", "configs/*/rtl", "configs/*/traces"],
                          "env_vars": {"RAY_ADDRESS": "<head>:<gcs port>", "BOOMCPP_HOME": "<repo>", "BOOMCPP_TRACE_BUCKET": "<your bucket>"}}' \\
     -- python -m pipeline.run_pipeline --config MegaBoomV3HumanCommitLogTMAConfig --name mega [--stages rtl,traces,bundle] [--benches ...]

Stages (see the design page):  rtl [chipyard node]: apply the pinned Chipyard state, add the Ckpt<config> variant,
elaborate, walk the hierarchy, derive the manifest from the rules, extract specs, inject taps, build the trace
simulator;  traces [verilator nodes]: one task per bench (gen_traces.trace_bench), uploads per bench;
bundle [head]: corpus.json + bundle.json with every hash.  Outputs: configs/<name>/ on the head and
s3://<bucket>/<prefix>/ (traces per bench, _rtl/ for the simulator and tapped Verilog).
"""
from __future__ import annotations
import argparse, base64, hashlib, io, json, os, subprocess, sys, tarfile, time
from pathlib import Path
import yaml

HOME = Path(os.environ.get("BOOMCPP_HOME", Path(__file__).resolve().parent.parent))   # persistent boomcpp checkout on the head
HERE = Path(__file__).resolve().parent.parent                                           # job working dir (may be a temp copy)
sys.path.insert(0, str(HERE))
import ray
from chia.base.ChiaFunction import ChiaFunction, get
import chia
_CHIA_PKG = next(Path(p).resolve() for p in chia.__path__ if Path(p).is_dir() and (Path(p) / "base").is_dir())
RUNTIME_ENV = {"py_modules": [str(_CHIA_PKG)]}
BUCKET = os.environ.get("BOOMCPP_TRACE_BUCKET", "")   # S3 bucket for traces and the RTL bundle (required for the cluster stages)
CHIPYARD_NODE_DIR = os.environ.get("BOOMCPP_NODE_CHIPYARD", "/home/ray/chipyard")

def sha256b(b: bytes) -> str: return hashlib.sha256(b).hexdigest()
def log(msg): print(f"{time.strftime('%H:%M:%S')} [pipeline] {msg}", flush=True)

# ------------------------------------------------------------------ stage 1: RTL (chipyard node)
@ChiaFunction(resources={"chipyard": 1})
def rtl_stage(state: dict, base_config: str, rules_text: str, boomcpp_files: dict, chipyard_dir: str = CHIPYARD_NODE_DIR, make_jobs: int = 16, timeout_s: int = 4 * 3600) -> dict:
    """On the build node: pinned RTL state -> elaborated Verilog -> hierarchy/manifest/specs -> tapped trace simulator."""
    import shutil, tempfile
    sys.path.insert(0, str(Path.cwd()))
    subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "pyyaml"], capture_output=True)
    import yaml as _y
    from pipeline import chipyard_state, ckpt_config, hierarchy, manifest, specs
    t = {}; t0 = time.time(); cy = Path(chipyard_dir); out = {"ok": False, "log": []}
    def sh(cmd, cwd, timeout):
        r = subprocess.run(["bash", "-lc", f"source {cy}/env.sh >/dev/null 2>&1; {cmd}"], cwd=cwd, capture_output=True, text=True, timeout=timeout)
        out["log"].append(f"$ {cmd}\n" + (r.stdout + r.stderr)[-3000:]); return r
    try:
        out["state"] = chipyard_state.apply(state, cy, log=lambda m: out["log"].append(m)); t["state_s"] = time.time() - t0
        cfg = ckpt_config.ensure(cy, base_config); out["ckpt_config"] = cfg
        # the boomcpp pieces the trace build needs (bct.mk, sampler, trace.cc, injector), shipped by value
        bc = Path(tempfile.mkdtemp(prefix="boomcpp_rtl_"))
        for rel, txt in boomcpp_files.items(): (bc / rel).parent.mkdir(parents=True, exist_ok=True); (bc / rel).write_text(txt)
        sims = cy / "sims/verilator"; t1 = time.time()
        r = sh(f"make verilog CONFIG={cfg} -j{make_jobs}", sims, timeout_s)
        if r.returncode: out["error"] = "elaboration failed"; return out
        t["elaborate_s"] = time.time() - t1
        gen = sims / "generated-src" / f"chipyard.harness.TestHarness.{cfg}" / "gen-collateral"
        if not gen.exists(): out["error"] = f"no gen-collateral at {gen}"; return out
        h = hierarchy.build(gen); rules = _y.safe_load(rules_text)
        man = manifest.derive(h, rules, base_config)
        sd = bc / "specs"; specs.generate(gen, man, sd, python=sys.executable)
        man = manifest.derive(h, rules, base_config, specs_dir=sd)            # fill port counts from the specs
        mp = bc / "modules.yaml"; mp.write_text(_y.safe_dump(man, sort_keys=False, width=200))
        r = subprocess.run([sys.executable, str(bc / "harness/rtl/inject_taps.py"), str(gen), str(mp)], capture_output=True, text=True); out["log"].append(r.stdout + r.stderr)
        if r.returncode: out["error"] = "tap injection failed"; return out
        t2 = time.time()
        r = sh(f"make -f Makefile -f {bc}/harness/rtl/bct.mk trace CONFIG={cfg} BOOMCPP={bc} -j{make_jobs}", sims, timeout_s)
        if r.returncode: out["error"] = "trace simulator build failed"; return out
        t["verilate_s"] = time.time() - t2
        simp = sims / f"simulator-chipyard.harness-{cfg}-trace"
        libs = {}
        for line in subprocess.run(["ldd", str(simp)], capture_output=True, text=True).stdout.splitlines():
            parts = line.split()
            if "=>" in parts and "conda-env" in line: libs[parts[0]] = base64.b64encode(Path(parts[2]).read_bytes()).decode()
        verilog = {}
        for e in man["modules"]:
            f = gen / f"{e['module']}.sv"
            if f.exists(): verilog[f.name] = f.read_text(errors="ignore")
        for f in ("TestHarness.sv", "ChipTop.sv", "TestDriver.v"):
            if (gen / f).exists(): verilog[f] = (gen / f).read_text(errors="ignore")
        out.update(ok=True, sim_b64=base64.b64encode(simp.read_bytes()).decode(), sim_sha256=sha256b(simp.read_bytes()), libs_b64=libs,
                   hierarchy=h, manifest_yaml=mp.read_text(), specs={p.name: p.read_text() for p in sd.iterdir()}, verilog=verilog, timings=t,
                   verilator=subprocess.run(["bash", "-lc", f"source {cy}/env.sh >/dev/null 2>&1; verilator --version"], capture_output=True, text=True).stdout.strip(),
                   chipyard_head=subprocess.run(["git", "-C", str(cy), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip(), node=subprocess.run(["hostname"], capture_output=True, text=True).stdout.strip())
        shutil.rmtree(bc, ignore_errors=True)
        return out
    except Exception as e:
        import traceback; out["error"] = f"{type(e).__name__}: {e}"; out["traceback"] = traceback.format_exc()[-3000:]; return out

def boomcpp_rtl_files() -> dict:
    files = {}
    for rel in ("harness/rtl/bct.mk", "harness/rtl/bct_hook.sv", "harness/rtl/bct_sampler.cc", "harness/rtl/bct_main.cc", "harness/rtl/inject_taps.py", "kernel/trace.cc", "kernel/trace.hh", "kernel/bits.hh",
                "harness/portspec.py", "pipeline/__init__.py", "pipeline/chipyard_state.py", "pipeline/ckpt_config.py", "pipeline/hierarchy.py", "pipeline/manifest.py", "pipeline/specs.py"):
        p = HERE / rel
        if p.exists(): files[rel] = p.read_text()
    return files

# ------------------------------------------------------------------ stage 2: traces (verilator nodes)
@ChiaFunction(resources={"verilator_run": 1})
def trace_stage_task(*a, **k) -> dict:
    sys.path.insert(0, str(Path.cwd() / "harness"))
    import gen_traces
    return gen_traces.trace_bench(*a, **k)

def corpus_items(cdef: dict, names: dict, benches: list[str] | None, no_ckpt: bool):
    for split in ("train", "holdout"):
        for group, lst in names[split].items():
            for n in lst:
                if benches and n not in benches: continue
                if group == "ckpt":
                    if no_ckpt: continue
                    yield n, "ckpt", group, split, None
                else: yield n, "ubench", group, split, HOME / cdef.get("elf_dir", "benchmarks/bin") / f"{n}.riscv"

def ckpt_keys(bucket: str) -> dict:
    import boto3
    s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1")); keys = {}
    for page in s3.get_paginator("list_objects_v2").paginate(Bucket=bucket):
        for o in page.get("Contents", []):
            if o["Key"].endswith(".fesvr.elf"): keys[Path(o["Key"]).name[:-len(".fesvr.elf")]] = o["Key"]
    return keys

# ------------------------------------------------------------------ driver
def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", required=True, help="base Chipyard config (e.g. MegaBoomV3HumanCommitLogTMAConfig); the pipeline builds Ckpt<config>")
    ap.add_argument("--name", required=True, help="short name: outputs go to configs/<name>/ and s3://.../<prefix>/")
    ap.add_argument("--rules", default="pipeline/rules_boom.yaml"); ap.add_argument("--corpus", default="pipeline/corpus_v1.yaml")
    ap.add_argument("--state", default="configs/chipyard_pin.json", help="pinned Chipyard commit (pipeline/chipyard_state.py)")
    ap.add_argument("--prefix", default=None, help="S3 prefix (default boomcpp-traces/v2/<name>)")
    ap.add_argument("--stages", default="rtl,traces,bundle"); ap.add_argument("--benches", nargs="*"); ap.add_argument("--no-ckpt", action="store_true")
    ap.add_argument("--force-rtl", action="store_true"); ap.add_argument("--force-traces", action="store_true")
    ap.add_argument("--compare-manifest", help="existing modules.yaml to compare the derived one with (regression)")
    ap.add_argument("--compare-specs", help="existing specs dir to compare with (regression)")
    ap.add_argument("--compare-traces", help="dir of <bench>/run.json from an earlier trace set: compare per-module sha256 (regression)")
    ap.add_argument("--max-inflight", type=int, default=40)
    ap.add_argument("--local-rtl", help="run the rtl stage on this machine against the given Chipyard checkout instead of a chipyard node")
    ap.add_argument("--jobs", type=int, default=16, help="make -j for the rtl stage")
    a = ap.parse_args()
    stages = set(a.stages.split(",")); prefix = a.prefix or f"boomcpp-traces/v2/{a.name}"
    outdir = HOME / "configs" / a.name; outdir.mkdir(parents=True, exist_ok=True)
    import boto3; s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    if not (a.local_rtl and stages == {"rtl"}): ray.init(address=os.environ.get("RAY_ADDRESS", "auto"), log_to_driver=False, runtime_env=RUNTIME_ENV)
    from pipeline import chipyard_state as _cs; state = _cs.load(HOME / a.state); rules_text = (HERE / a.rules).read_text()
    cdef = yaml.safe_load((HERE / a.corpus).read_text()); names = json.loads((HOME / cdef["names_from"]).read_text())
    cdef["ckpt"]["bucket"] = cdef["ckpt"].get("bucket") or os.environ.get("BOOMCPP_CKPT_BUCKET", "")
    rtl_json = outdir / "rtl.json"
    # ---------------- rtl
    if "rtl" in stages and (a.force_rtl or not rtl_json.exists()):
        log(f"rtl stage: {a.config} (Ckpt variant) on {'this machine, ' + a.local_rtl if a.local_rtl else 'a chipyard node'}; Chipyard state {state['digest']}")
        t0 = time.time()
        r = rtl_stage(state, a.config, rules_text, boomcpp_rtl_files(), chipyard_dir=a.local_rtl, make_jobs=a.jobs) if a.local_rtl else get(rtl_stage.chia_remote(state, a.config, rules_text, boomcpp_rtl_files(), make_jobs=a.jobs))
        (outdir / "rtl_stage.log").write_text("\n".join(r.get("log", [])) + ("\n" + r.get("traceback", "") if r.get("traceback") else ""))
        if not r.get("ok"): log(f"rtl stage FAILED: {r.get('error')} (see {outdir / 'rtl_stage.log'})"); return 1
        (outdir / "hierarchy.json").write_text(json.dumps(r["hierarchy"], indent=1)); (outdir / "modules.yaml").write_text(r["manifest_yaml"])
        sd = outdir / "specs"; sd.mkdir(exist_ok=True)
        for fn, txt in r["specs"].items(): (sd / fn).write_text(txt)
        vd = outdir / "rtl" / "verilog"; vd.mkdir(parents=True, exist_ok=True)
        for fn, txt in r["verilog"].items(): (vd / fn).write_text(txt)
        sim = base64.b64decode(r["sim_b64"]); simd = outdir / "sim"; simd.mkdir(exist_ok=True); (simd / "simulator").write_bytes(sim)
        for fn, b in r["libs_b64"].items(): (simd / fn).write_bytes(base64.b64decode(b))
        s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/simulator", Body=sim)
        for fn, b in r["libs_b64"].items(): s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/lib/{fn}", Body=base64.b64decode(b))
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w:gz") as tf:
            for fn in sorted(r["verilog"]): tf.add(vd / fn, arcname=fn)
        s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/verilog.tar.gz", Body=buf.getvalue())
        meta = {"base_config": a.config, "ckpt_config": r["ckpt_config"], "chipyard_state_digest": state["digest"], "chipyard_base_commit": state["base_commit"], "chipyard_head_on_node": r["chipyard_head"],
                "boom_commit": state["submodules"].get("generators/boom", {}).get("commit"), "verilator": r["verilator"], "sim_sha256": r["sim_sha256"], "sim_bytes": len(sim), "libs": sorted(r["libs_b64"]),
                "timings_s": {k: round(v) for k, v in r["timings"].items()}, "node": r["node"], "n_instances": r["hierarchy"]["n_instances"], "built": time.strftime("%Y-%m-%dT%H:%M:%S"), "s3": f"s3://{BUCKET}/{prefix}/_rtl/"}
        rtl_json.write_text(json.dumps(meta, indent=1))
        log(f"rtl stage done in {(time.time()-t0)/60:.1f} min: {meta['n_instances']} instances, sim {len(sim)//1024} KB, timings {meta['timings_s']}")
        from pipeline import manifest as M_, specs as S_
        if a.compare_manifest:
            info = []; d = M_.compare(yaml.safe_load(r["manifest_yaml"]), yaml.safe_load(open(HOME / a.compare_manifest)), info)
            log("manifest regression: " + ("OK (structurally identical)" if not d else "DIFFERENCES: " + "; ".join(d[:10])))
        if a.compare_specs:
            d = S_.compare(sd, HOME / a.compare_specs); log("specs regression: " + ("OK (identical)" if not d else "DIFFERENCES: " + "; ".join(d[:10])))
    elif "rtl" in stages: log(f"rtl stage: outputs exist ({rtl_json}); skipping (use --force-rtl to rebuild)")
    if not rtl_json.exists(): log("no rtl outputs; cannot continue"); return 1
    # ---------------- traces
    tdir = outdir / "traces"; tdir.mkdir(exist_ok=True)
    if "traces" in stages:
        man = yaml.safe_load((outdir / "modules.yaml").read_text()); specs = {p.name: p.read_text() for p in (outdir / "specs").iterdir()}
        module_ids = [l.split()[0] for l in specs["bct_modules.txt"].splitlines() if l.strip()]
        simd = outdir / "sim"
        if not (simd / "simulator").exists():
            simd.mkdir(exist_ok=True); (simd / "simulator").write_bytes(s3.get_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/simulator")["Body"].read())
            for o in s3.list_objects_v2(Bucket=BUCKET, Prefix=f"{prefix}/_rtl/lib/").get("Contents", []): (simd / Path(o["Key"]).name).write_bytes(s3.get_object(Bucket=BUCKET, Key=o["Key"])["Body"].read())
        sim_ref = ray.put((simd / "simulator").read_bytes()); libs_ref = ray.put({p.name: p.read_bytes() for p in simd.iterdir() if p.name != "simulator"}); specs_ref = ray.put(specs)
        items = list(corpus_items(cdef, names, a.benches, a.no_ckpt))
        def done_ok(n):
            f = tdir / n / "result.json"
            if not f.exists(): return False
            r = json.loads(f.read_text()); return bool(r.get("ok"))
        todo = [it for it in items if a.force_traces or not done_ok(it[0])]
        log(f"traces stage: {len(items)} benches, {len(todo)} to run -> s3://{BUCKET}/{prefix}/")
        ck = ckpt_keys(cdef["ckpt"]["bucket"]) if any(it[1] == "ckpt" for it in todo) else {}
        refs = {}; pending_items = list(todo); n_ok = n_bad = 0
        def submit(it):
            n, kind, group, split, elf = it
            url = None; eb = None; mem = 6 * 10**9
            if kind == "ckpt":
                key = ck[n]; sz = s3.head_object(Bucket=cdef["ckpt"]["bucket"], Key=key)["ContentLength"]; mem = int(sz + 3e9)
                url = s3.generate_presigned_url("get_object", Params={"Bucket": cdef["ckpt"]["bucket"], "Key": key}, ExpiresIn=7 * 86400)
            else: eb = elf.read_bytes()
            puts = {fn: s3.generate_presigned_url("put_object", Params={"Bucket": BUCKET, "Key": f"{prefix}/{n}/{fn}"}, ExpiresIn=7 * 86400) for fn in [f"{m}.bct" for m in module_ids] + ["run.json", "sim.err", "sim.log"]}
            if kind != "ckpt": puts["bench.elf"] = s3.generate_presigned_url("put_object", Params={"Bucket": BUCKET, "Key": f"{prefix}/{n}/bench.elf"}, ExpiresIn=7 * 86400)
            timeout = cdef["sim"]["ckpt_timeout_s"] if kind == "ckpt" else cdef["sim"]["timeout_s"]
            ref = trace_stage_task.options(memory=mem).chia_remote(n, kind, url, eb, sim_ref, libs_ref, specs_ref, puts, cdef["sim"]["max_cycles"], None, cdef["ckpt"]["warmup_insts"], cdef["ckpt"]["roi_insts"], timeout, cdef["ckpt"]["roi_start_pc"])
            refs[ref] = it
        while pending_items and len(refs) < a.max_inflight: submit(pending_items.pop(0))
        spec_rb = {}
        for e in man["modules"]:
            if e["role"] in ("loop", "parent"): spec_rb[e["id"]] = (e["in_bits"] + e["out_bits"] + 7) // 8
        while refs:
            done, _ = ray.wait(list(refs), num_returns=1, timeout=600)
            for ref in done:
                n, kind, group, split, elf = refs.pop(ref)
                try: r = ray.get(ref)
                except Exception as e: r = {"error": f"{type(e).__name__}: {str(e)[:500]}", "passed": False, "n_files": 0, "timed_out": False, "wall_s": 0, "sampled_cycles": None, "bytes": 0, "files": {}, "uploaded": {}}
                files = r.get("files", {})
                problems = [f"{fn}: record_bytes {v.get('record_bytes')} != spec {spec_rb.get(fn[:-4])}" for fn, v in files.items() if fn.endswith(".bct") and spec_rb.get(fn[:-4]) not in (None, v.get("record_bytes"))]
                problems += [f"{fn}: cycles {v.get('cycles')} != sampled {r.get('sampled_cycles')}" for fn, v in files.items() if fn.endswith(".bct") and v.get("cycles") not in (None, r.get("sampled_cycles"))]
                problems += [f"missing trace {m}.bct" for m in module_ids if f"{m}.bct" not in files]
                ok = bool(r.get("passed") and not r.get("timed_out") and all(v == 0 for v in r.get("uploaded", {}).values()) and not problems and not r.get("error"))
                r.update(name=n, kind=kind, group=group, split=split, ok=ok, problems=problems, s3=f"s3://{BUCKET}/{prefix}/{n}/")
                d = tdir / n; d.mkdir(exist_ok=True); (d / "sim.err.tail").write_text(r.pop("sim_err_tail", "")); (d / "result.json").write_text(json.dumps(r, indent=1))
                n_ok += ok; n_bad += (not ok)
                log(f"{n_ok+n_bad}/{len(todo)} {'ok ' if ok else 'BAD'} {n:48} cycles={r.get('sampled_cycles')} files={len(files)} {r.get('bytes',0)/1e6:.1f}MB [{r.get('wall_s')}s] {r.get('error','')} {'; '.join(problems[:2])}")
                while pending_items and len(refs) < a.max_inflight: submit(pending_items.pop(0))
            if not done: log(f"waiting: {len(refs)} running, {len(pending_items)} queued")
        log(f"traces stage done: {n_ok} ok, {n_bad} bad")
        if a.compare_traces:
            same = diff = missing = 0
            for it in items:
                n = it[0]; mine = tdir / n / "result.json"; theirs = Path(a.compare_traces) / n / "run.json"
                if not mine.exists() or not theirs.exists(): missing += 1; continue
                fa = json.loads(mine.read_text()).get("files", {}); fb = json.loads(theirs.read_text()).get("files", {})
                for fn, v in fa.items():
                    if fn in fb:
                        if v["sha256"] == fb[fn]["sha256"]: same += 1
                        else: diff += 1; log(f"trace regression: {n}/{fn} differs from the earlier set")
            log(f"trace regression: {same} files identical, {diff} differ, {missing} benches without a counterpart")
    # ---------------- bundle
    if "bundle" in stages:
        results = {p.parent.name: json.loads(p.read_text()) for p in tdir.glob("*/result.json")}
        corpus = {"version": 2, "config": a.name, "base_config": a.config, "s3_prefix": f"s3://{BUCKET}/{prefix}/", "train": {}, "holdout": {}, "benches": {}}
        for n, kind, group, split, elf in corpus_items(cdef, names, None, False):
            r = results.get(n)
            if not r or not r.get("ok"): continue
            corpus[split].setdefault(group, []).append(n)
            corpus["benches"][n] = {"kind": kind, "group": group, "split": split, "rtl_cycles": r.get("sampled_cycles"), "harness_cycles": r.get("harness_cycles"), "marks": r.get("marks"), "files": {fn: v.get("sha256") for fn, v in r.get("files", {}).items()}}
        (outdir / "corpus.json").write_text(json.dumps(corpus, indent=1))
        rtl = json.loads(rtl_json.read_text()); sd = outdir / "specs"
        bundle = {"name": a.name, **rtl, "rules_sha256": sha256b((HERE / a.rules).read_bytes()), "manifest_sha256": sha256b((outdir / "modules.yaml").read_bytes()),
                  "specs_sha256": sha256b(b"".join(p.read_bytes() for p in sorted(sd.iterdir()))), "n_modules": sum(1 for l in (sd / "bct_modules.txt").read_text().splitlines() if l.strip()),
                  "benches_ok": len(corpus["benches"]), "benches_total": sum(len(v) for s in ("train", "holdout") for v in names[s].values()), "trace_bytes": sum(sum(v.get("bytes", 0) for v in r.get("files", {}).values()) for r in results.values() if r.get("ok")),
                  "created": time.strftime("%Y-%m-%dT%H:%M:%S")}
        (outdir / "bundle.json").write_text(json.dumps(bundle, indent=1))
        s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/bundle.json", Body=json.dumps(bundle).encode()); s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/corpus.json", Body=json.dumps(corpus).encode())
        s3.put_object(Bucket=BUCKET, Key=f"{prefix}/_rtl/modules.yaml", Body=(outdir / "modules.yaml").read_bytes())
        log(f"bundle: {bundle['benches_ok']}/{bundle['benches_total']} benches, {bundle['n_modules']} modules, {bundle['trace_bytes']/1e9:.2f} GB of traces -> {outdir / 'bundle.json'}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
