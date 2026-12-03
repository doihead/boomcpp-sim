#!/usr/bin/env python3
"""Build + evaluate one module model against a trace list and (optionally)
record the result in the module's loop DB.  This is the non-LLM half of a
module turn; the manager calls it on a cpp worker, and it is also the local
CLI used during the pilot.

  python loop/evaluate.py --module tile.frontend.fb --traces a.bct b.bct [--record --db loops/tile.frontend.fb/loop.db --parent ID]
  python loop/evaluate.py --module tile.frontend.fb --corpus train --cache ~/boomcpp_trace_cache

Model source: modules/<id>/model.hh must define MODEL_T (default <Module>Model).
"""
from __future__ import annotations
import argparse, json, os, subprocess, sys, time
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE / "loop"))

def manifest_entry(module_id: str) -> dict:
    import yaml
    for m in yaml.safe_load(open(HERE / "modules.yaml"))["modules"]:
        if m["id"] == module_id: return m
    raise SystemExit(f"unknown module id {module_id}")

def corpus_benches(split: str, exclude_ckpt: bool = False) -> list[str]:
    c = json.loads((HERE / "traces" / "corpus_v1.json").read_text())
    out = []
    for g, names in c[split].items():
        if exclude_ckpt and g == "ckpt": continue
        out += names
    return out

NS_MSG = ("NAMESPACE CHECK FAILED: the stitched SoC compiles every model inside its own namespace (namespace m_<id> { #include \"modules/<id>/model.hh\" }), "
          "so a model must not refer to its own symbols with a leading :: (e.g. ::lsu::lane -> lsu::lane) or define things that only work at global scope.\n")

def namespace_check(module_id: str, module: str, build_dir: Path, composite_hdr: str | None = None) -> tuple[bool, str]:
    """Compile the model wrapped in a namespace, exactly as harness/gen_merged.py does, so a model that only builds at global scope is rejected here."""
    zd = os.environ.get("ZSTD_DIR", "system"); inc = [] if zd == "system" else [f"-I{zd}/include"]
    tu = build_dir / f"nscheck_{module_id}.cc"
    hdr = f'#include "{composite_hdr}"\n' if composite_hdr else f'#include "{module}_ports.hh"\n'
    tu.write_text("#include <algorithm>\n#include <array>\n#include <bitset>\n#include <cassert>\n#include <cmath>\n#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n#include <cstring>\n#include <deque>\n#include <functional>\n#include <limits>\n#include <map>\n#include <memory>\n#include <numeric>\n#include <optional>\n#include <set>\n#include <string>\n#include <tuple>\n#include <unordered_map>\n#include <unordered_set>\n#include <utility>\n#include <vector>\n"
                  # the same kernel headers harness/gen_merged.py includes at global scope (pragma once: a model's own nested include of
                  # one of them is then skipped, exactly as in the stitched tree, so a `namespace boomcpp {...}` forward declaration inside
                  # the model opens a nested namespace here too and is rejected -- 2026-10-12, medium_v2 tile)
                  "".join(f'#include "kernel/{h}"\n' for h in ("bits.hh", "module.hh", "simd512.hh", "trace.hh", "composite.hh", "merged.hh", "uop_image.hh", "idle_latch.hh", "exe_memo.hh", "copy.hh") if (HERE / "kernel" / h).exists()) + hdr +
                  f'namespace m_nscheck {{\n#include "modules/{module_id}/model.hh"\n}}\n')
    p = subprocess.run(["g++", "-std=c++20", "-fsyntax-only", "-w", "-I.", f"-I{build_dir}", *inc, str(tu)], cwd=HERE, capture_output=True, text=True)
    return p.returncode == 0, "" if p.returncode == 0 else NS_MSG + p.stderr[-6000:]

def build(module_id: str, module: str, model_t: str, build_dir: Path, jobs: int = 4) -> tuple[bool, str, Path]:
    build_dir.mkdir(parents=True, exist_ok=True)
    zd = os.environ.get("ZSTD_DIR", "system")
    cmd = ["make", "-j", str(jobs), f"B={build_dir}", f"PY={sys.executable}", f"ZSTD_DIR={zd}", f"{build_dir}/{module}_ports.hh", f"{build_dir}/trace.o"]
    p = subprocess.run(cmd, cwd=HERE, capture_output=True, text=True)
    if p.returncode: return False, p.stdout + p.stderr, Path()
    exe = build_dir / f"eval_{module_id}"
    cmd = ["make", f"B={build_dir}", f"PY={sys.executable}", f"ZSTD_DIR={zd}", f"MODULE={module}", f"MODEL_T={model_t}", str(exe)]
    p = subprocess.run(cmd, cwd=HERE, capture_output=True, text=True)
    if p.returncode: return False, (p.stdout + p.stderr)[-20000:], exe
    ok, msg = namespace_check(module_id, module, build_dir)
    return ok, ((p.stdout + p.stderr)[-12000:] + msg), exe

def build_composite(module_id: str, module: str, model_t: str, build_dir: Path, children: list[dict], jobs: int = 4) -> tuple[bool, str, Path]:
    build_dir.mkdir(parents=True, exist_ok=True)
    zd = os.environ.get("ZSTD_DIR", "system")
    hdrs = [f"{build_dir}/{module}_ports.hh"] + [f"{build_dir}/{c['module']}_ports.hh" for c in children] + [f"{build_dir}/{module_id}_composite.hh", f"{build_dir}/trace.o"]
    p = subprocess.run(["make", "-j", str(jobs), f"B={build_dir}", f"PY={sys.executable}", f"ZSTD_DIR={zd}", *hdrs], cwd=HERE, capture_output=True, text=True)
    if p.returncode: return False, p.stdout + p.stderr, Path()
    exe = build_dir / f"evalc_{module_id}"
    p = subprocess.run(["make", f"B={build_dir}", f"PY={sys.executable}", f"ZSTD_DIR={zd}", f"MODEL_T={model_t}", str(exe)], cwd=HERE, capture_output=True, text=True)
    if p.returncode: return False, (p.stdout + p.stderr)[-20000:], exe
    ok, msg = namespace_check(module_id, module, build_dir, composite_hdr=f"{module_id}_composite.hh")
    return ok, ((p.stdout + p.stderr)[-12000:] + msg), exe

def evaluate_composite(exe: Path, benches: list[tuple[str, str, dict]], window: int = 8, timeout_s: int = 3600, max_cycles: int = 0) -> tuple[dict, str]:
    """benches: (bench, parent_trace, {inst: child_trace}).  Aggregates per-bench JSON into the standard score."""
    per = []; err = ""; matched = total = 0; ok_n = 0; secs = 0.0
    for bench, ptrace, kids in benches:
        oj = exe.parent / f"{exe.name}.{bench}.json"
        cmd = [str(exe), "--parent", ptrace, "--json", str(oj), "--window", str(window)] + (["--max-cycles", str(max_cycles)] if max_cycles else []) + [x for inst, tr in kids.items() for x in ("--child", f"{inst}={tr}")]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s)
        err += f"== {bench}\n" + r.stderr[-20000:]
        s = json.loads(oj.read_text()) if oj.exists() else {"cycles": 0, "matched": 0, "ok": False, "kind": "crash", "ports": [], "cycles_per_second": 0}
        per.append({"trace": ptrace, "cycles": s["cycles"], "matched": s["matched"], "ok": s["ok"], "first_mismatch_ports": s["ports"], "kind": s["kind"]})
        matched += s["matched"]; total += s["cycles"]; ok_n += bool(s["ok"]); secs += (s["matched"] / s["cycles_per_second"]) if s["cycles_per_second"] else 0
    score = {"traces": len(benches), "traces_matched": ok_n, "cycles_total": total, "matched_cycles_total": matched, "cycles_per_second": (matched / secs) if secs else 0, "per_trace": per}
    return score, err[-60000:]

def evaluate(exe: Path, traces: list[str], window: int = 8, timeout_s: int = 3600) -> tuple[dict, str]:
    out_json = exe.parent / f"{exe.name}.score.json"
    p = subprocess.run([str(exe), "--json", str(out_json), "--window", str(window), *traces], capture_output=True, text=True, timeout=timeout_s)
    score = json.loads(out_json.read_text()) if out_json.exists() else {"traces": len(traces), "traces_matched": 0, "cycles_total": 0, "matched_cycles_total": 0, "cycles_per_second": 0, "per_trace": [], "crash": p.returncode}
    return score, p.stderr[-60000:]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--module", required=True, help="manifest id"); ap.add_argument("--traces", nargs="*")
    ap.add_argument("--corpus", choices=["train", "holdout"]); ap.add_argument("--no-ckpt", action="store_true")
    ap.add_argument("--cache", default=os.environ.get("BOOMCPP_TRACE_CACHE", str(Path.home() / "boomcpp_trace_cache")))
    ap.add_argument("--local-traces", default=None, help="dir with <bench>/<id>.bct (skip S3)")
    ap.add_argument("--model-t", default=None); ap.add_argument("--build-dir", default=None)
    ap.add_argument("--window", type=int, default=8); ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--max-cycles", type=int, default=0, help="stop each trace after N cycles (quick smoke runs; 0 = full)")
    ap.add_argument("--record", action="store_true"); ap.add_argument("--db", default=None); ap.add_argument("--parent", default=None)
    ap.add_argument("--summary", default=""); ap.add_argument("--model-name", default="")
    ap.add_argument("--composite", action="store_true", help="parent module: glue model + children as replay stubs; --traces are the PARENT traces, children are found next to them (<dir>/<child id>.bct)")
    a = ap.parse_args()
    m = manifest_entry(a.module); module = m["module"]; model_t = a.model_t or f"{module}Model"
    trace_id = m.get("trace_module", a.module)      # harness pseudo-module replays the DigitalTop trace
    import yaml as _yaml
    allman = {x["id"]: x for x in _yaml.safe_load(open(HERE / "modules.yaml"))["modules"]}
    children = [allman[c] for c in m.get("children", [])] if a.composite else []
    bdir = Path(a.build_dir or (HERE / "build" / a.module))
    traces = list(a.traces or [])
    bench_of = {}
    if a.corpus:
        benches = corpus_benches(a.corpus, a.no_ckpt)
        if a.local_traces:
            for b in benches:
                p = Path(a.local_traces) / b / f"{trace_id}.bct"
                if p.exists(): traces.append(str(p)); bench_of[str(p)] = b
        else:
            out = subprocess.run([sys.executable, str(HERE / "harness/fetch_traces.py"), "--module", trace_id, "--cache", a.cache, "--bench", *benches], capture_output=True, text=True)
            for line in out.stdout.splitlines():
                if line and not line.startswith("#"): traces.append(line); bench_of[line] = Path(line).parent.name
    if not traces: raise SystemExit("no traces")
    t0 = time.time()
    if a.composite: ok, blog, exe = build_composite(a.module, module, model_t, bdir, children, a.jobs)
    else: ok, blog, exe = build(a.module, module, model_t, bdir, a.jobs)
    build_s = time.time() - t0
    if not ok:
        print(blog[-4000:], file=sys.stderr); print(f"BUILD FAILED ({build_s:.0f}s)")
        score = {"traces": len(traces), "traces_matched": 0, "cycles_total": 0, "matched_cycles_total": 0, "cycles_per_second": 0, "per_trace": []}; report = ""
    elif a.composite:
        benches = []
        for ptrace in traces:
            d = Path(ptrace).parent; kids = {c["instance_path"].split(".")[-1]: str(d / f"{c['id']}.bct") for c in children if (d / f"{c['id']}.bct").exists()}
            benches.append((d.name, ptrace, kids))
        score, report = evaluate_composite(exe, benches, a.window, max_cycles=a.max_cycles)
        (bdir / f"eval_{a.module}.score.json").write_text(json.dumps(score))   # same file the leaf path produces; the manager reads it
    else:
        score, report = evaluate(exe, traces, a.window)
    if ok:
        print(report[-6000:], file=sys.stderr)
        print(f"SCORE module={a.module} matched={score['matched_cycles_total']}/{score['cycles_total']} traces={score['traces_matched']}/{score['traces']} {score['cycles_per_second']} cyc/s build={build_s:.0f}s")
    if a.record:
        from db import LoopDB
        db = LoopDB(Path(a.db or (HERE / "loops" / a.module / "loop.db")))
        src = (HERE / "modules" / a.module / "model.hh").read_text()
        eid = db.insert(module_id=a.module, iteration=db.next_iteration(), parent_id=a.parent, model_name=a.model_name, source_diff="", source_blob=src,
                        build_ok=int(ok), build_log=blog[-20000:], matched_cycles=score["matched_cycles_total"], cycles_total=score["cycles_total"],
                        traces_matched=score["traces_matched"], traces_total=score["traces"], cycles_per_second=score["cycles_per_second"],
                        per_trace=score["per_trace"], changes_summary=a.summary)
        db.record_corpus(eid, [{"bench": bench_of.get(t["trace"], Path(t["trace"]).parent.name), "split": a.corpus or "adhoc", "cycles": t["cycles"], "matched": t["matched"], "ok": t["ok"]} for t in score["per_trace"]])
        print(f"recorded entry {eid} in {db.path}")
    return 0 if ok and score["traces_matched"] == score["traces"] else 1

if __name__ == "__main__": sys.exit(main())
