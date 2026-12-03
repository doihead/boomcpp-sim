#!/usr/bin/env python3
"""Run ONE module turn locally with the claude CLI (no Ray): prepare a
workspace from local traces, render the prompt, let the agent edit model.hh,
then run the official evaluation and record the entry in the module DB.

  python loop/local_turn.py --module tile.frontend.ftq --bench CF1 EM1 CS1 [--model claude-opus-5-5] [--max-turns 80] [--local-traces DIR]
"""
from __future__ import annotations
import argparse, io, json, os, shutil, subprocess, sys, tarfile, time
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE / "loop"))
from db import LoopDB, pack_module_dir, unpack_module_dir

def helpers():
    src = (HERE / "loop/manager.py").read_text().split('# ---------------------------------------------------------- worker side')[0]
    src = src.replace('import ray\nfrom chia.base.ChiaFunction import ChiaFunction, get\nfrom chia.models.claude import ClaudeCodeLLM, RateLimitError\nfrom chia.base.tools.BashTool import BashTool\nfrom db import LoopDB, pack_module_dir, unpack_module_dir\n', 'from db import LoopDB, pack_module_dir, unpack_module_dir\n')
    ns = {"__file__": str(HERE / "loop/manager.py")}; exec(src, ns); return ns

def history_block(db: LoopDB) -> str:
    rows = db.history(20)
    if not rows: return "(no previous entries)"
    lines = ["iter  entry         parent        build  matched/total        traces  cyc/s     summary"]
    for r in rows:
        lines.append(f"{r['iteration']:>4}  {r['entry_id']:<12}  {str(r['parent_id'] or '-'):<12}  {'ok ' if r['build_ok'] else 'FAIL'}  {r['matched_cycles']:>9}/{r['cycles_total']:<9}  {r['traces_matched']:>2}/{r['traces_total']:<2}  {int(r['cycles_per_second'] or 0):>8}  {(r['changes_summary'] or '')[:70]}")
    return "\n".join(lines)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--module", required=True); ap.add_argument("--bench", nargs="+", required=True)
    ap.add_argument("--model", default="claude-opus-5-5"); ap.add_argument("--max-turns", type=int, default=80)
    ap.add_argument("--claude-bin", default=os.environ.get("BOOMCPP_CLAUDE_BIN", "claude"),
                    help="Claude Code binary (the VS Code extension bundles 2.1.289; the PATH copy 2.1.275 lacks Opus 5.5)")
    ap.add_argument("--effort", default=None, help="passed as --effort to the CLI (e.g. medium); default: CLI/settings default")
    ap.add_argument("--local-traces", default=str(HERE.parent / "tmp/boomcpp_traces/v1"))
    ap.add_argument("--ws-root", default=str(HERE.parent / "tmp/boomcpp_ws_local")); ap.add_argument("--dry", action="store_true", help="prepare + prompt only")
    ap.add_argument("--timeout-s", type=int, default=3 * 3600)
    a = ap.parse_args()
    ns = helpers(); man = ns["manifest"](); m = man[a.module]; module = m["module"]
    db = LoopDB(HERE / "loops" / a.module / "loop.db"); it = db.next_iteration()
    parent = db.best(1); parent = parent[0] if parent else None
    skeleton_dir = HERE / "modules" / a.module
    model_blob = parent["source_blob"] if parent else (pack_module_dir(skeleton_dir) if (skeleton_dir / "model.hh").exists() else
        f'#pragma once\n#include "kernel/module.hh"\n#include "{module}_ports.hh"\n// {module} ({a.module}) model: fill in state, evaluate() and latch().\nstruct {module}Model : boomcpp::Module<{module}Ports> {{\n  void init() override {{}}\n  void evaluate() override {{}}\n  void latch() override {{}}\n}};\n')
    ws = Path(a.ws_root) / a.module / f"iter{it}"; shutil.rmtree(ws, ignore_errors=True); ws.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(ns["tree_tarball"]()), mode="r:gz") as tf: tf.extractall(ws)
    md = ws / "modules" / a.module; unpack_module_dir(model_blob, md)
    traces = [f"{a.local_traces}/{b}/{a.module}.bct" for b in a.bench]
    for t in traces: assert Path(t).exists(), t
    (ws / "train_traces.txt").write_text("\n".join(traces) + "\n")
    py = sys.executable
    (ws / "eval-local.sh").write_text(f"#!/bin/bash\ncd {ws} && ZSTD_DIR=system {py} loop/evaluate.py --module {a.module} --traces $(cat train_traces.txt) --jobs 8 \"$@\"\n"); os.chmod(ws / "eval-local.sh", 0o755)
    subprocess.run(["make", f"PY={py}", f"build/{module}_ports.hh", "build/trace.o"], cwd=ws, capture_output=True)
    prompt = (HERE / "loop/prompts/module_turn.md").read_text().format(
        module_id=a.module, module=module, instance_path=m["instance_path"],
        chisel_files=f"{ws}/rtl/boom-v3 (grep -rn 'class {module}'), {ws}/rtl/rocket", verilog_file=f"{ws}/rtl/verilog/{module}.sv",
        ports_json=f"traces/specs/{module}.ports.json", workspace=str(ws), python=py, n_train=len(traces), train_cycles="(see eval output)",
        history=history_block(db), parent_block=(f"entry {parent['entry_id']}: matched {parent['matched_cycles']}/{parent['cycles_total']} cycles. Summary: {parent['changes_summary']}" if parent else "none: you start from the skeleton model.hh"))
    (ws / "prompt.md").write_text(prompt)
    out_dir = HERE / "loops" / a.module / f"iter{it}"; out_dir.mkdir(parents=True, exist_ok=True); (out_dir / "prompt.md").write_text(prompt)
    print(f"[turn] {a.module} iter {it} workspace {ws}; parent={'skeleton' if not parent else parent['entry_id']}; {len(traces)} traces", flush=True)
    if a.dry: return 0
    t0 = time.time()
    # stream-json so the transcript is visible live in loops/<id>/iter<N>/claude.stream.jsonl
    cbin = a.claude_bin if Path(a.claude_bin).exists() else "claude"
    cmd = [cbin, "-p", "--model", a.model, "--max-turns", str(a.max_turns), "--output-format", "stream-json", "--verbose", "--permission-mode", "acceptEdits",
           "--allowedTools", "Bash,Read,Edit,Write,Grep,Glob", "--add-dir", str(ws)]
    if a.effort: cmd += ["--effort", a.effort]
    # Scrub the parent Claude Code session's environment: CLAUDECODE, CLAUDE_CODE_* (child-session
    # markers, messaging socket, entrypoint) and CLAUDE_EFFORT otherwise leak into the agent.
    env = {k: v for k, v in os.environ.items() if not (k.startswith("CLAUDE") or k in ("AI_AGENT",))}
    stream = out_dir / "claude.stream.jsonl"
    with stream.open("w") as so, (out_dir / "claude.stderr").open("w") as se:
        r = subprocess.run(cmd, input=prompt, cwd=ws, stdout=so, stderr=se, text=True, timeout=a.timeout_s, env=env)
    llm_s = time.time() - t0
    result_text = ""; cost = None; turns = None
    for line in stream.read_text().splitlines():
        try: ev = json.loads(line)
        except Exception: continue
        if ev.get("type") == "result": result_text = ev.get("result", "") or ""; cost = ev.get("total_cost_usd"); turns = ev.get("num_turns")
    summary = result_text.split("==SUMMARY==", 1)[-1].strip()[:1500] if result_text else ""
    print(f"[turn] agent done in {llm_s/60:.1f} min, rc={r.returncode}, turns={turns}, cost=${cost}", flush=True)
    # official evaluation
    ev = subprocess.run([py, str(ws / "loop/evaluate.py"), "--module", a.module, "--traces", *traces, "--jobs", "8", "--build-dir", str(ws / "build/official")], cwd=ws, capture_output=True, text=True, env={**os.environ, "ZSTD_DIR": "system"})
    (out_dir / "eval.stderr").write_text(ev.stderr)
    sj = ws / "build/official" / f"eval_{a.module}.score.json"; score = json.loads(sj.read_text()) if sj.exists() else None
    build_ok = score is not None
    model_out = pack_module_dir(md)
    s = score or {"traces": len(traces), "traces_matched": 0, "cycles_total": 0, "matched_cycles_total": 0, "cycles_per_second": 0, "per_trace": []}
    eid = db.insert(module_id=a.module, iteration=it, parent_id=parent["entry_id"] if parent else None, model_name=a.model, source_diff="", source_blob=model_out,
                    build_ok=int(build_ok), build_log=ev.stdout[-4000:], matched_cycles=s["matched_cycles_total"], cycles_total=s["cycles_total"], traces_matched=s["traces_matched"],
                    traces_total=s["traces"], cycles_per_second=s["cycles_per_second"], per_trace=s["per_trace"], changes_summary=summary or result_text[-600:], llm_session=f"local claude {a.model} turns={turns} cost={cost} {llm_s:.0f}s")
    db.record_corpus(eid, [{"bench": Path(t["trace"]).parent.name, "split": "train", "cycles": t["cycles"], "matched": t["matched"], "ok": t["ok"]} for t in s["per_trace"]])
    unpack_module_dir(model_out, out_dir / "module")
    print(f"[turn] entry {eid}: build={'ok' if build_ok else 'FAIL'} matched={s['matched_cycles_total']}/{s['cycles_total']} traces={s['traces_matched']}/{s['traces']} {int(s['cycles_per_second'])} cyc/s", flush=True)
    return 0
if __name__ == "__main__": sys.exit(main())
