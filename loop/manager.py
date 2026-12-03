#!/usr/bin/env python3
"""boomcpp loop manager: runs N independent per-module CHIA loops in one Ray
job, sharing the ``llm`` pool (6 claude-code containers) and the ``cpp``
evaluation pool.

  python3 loop/submit.py modules|convert <config> [<donor>] [manager args]   (fills in the runtime env below), or by hand:
  ray job submit --address http://<head>:<dashboard port> --no-wait --working-dir . \
     --runtime-env-json '{"excludes": ["chipyard", "build", "loops", "traces/*.bct"], "env_vars": {"RAY_ADDRESS": "<head>:<gcs port>",
        "BOOMCPP_CONFIG": "mega", "BOOMCPP_LOOPS_DIR": "<repo>/loops/mega", "BOOMCPP_CHIPYARD": "<chipyard checkout>",
        "BOOMCPP_TRACE_BUCKET": "<your bucket>", "BOOMCPP_MAX_LLM": "6"}}' \
     -- python -m loop.manager --modules tile.frontend.fb tile.frontend.ftq [--max-turns 50]
  (Worker nodes advertise a "cpp" resource, BOOMCPP_CPP_RESOURCE / BOOMCPP_CPP_PER_EVAL change what an evaluation takes.)

One module turn:
  1. parent = best entry of the module DB (or the hand-written skeleton),
  2. a workspace on a cpp worker gets the boomcpp tree, the parent's model.hh,
     the module's port header and its training traces (fetched from S3),
  3. the agent (claude-opus-5-5) edits model.hh using a bash tool that runs
     in that workspace (make eval-local = build + comparator on train traces),
  4. the official evaluation (build + eval on all train traces) runs on the
     same worker and the entry is inserted; on all-train-match the holdout
     traces run too; all-holdout-match freezes the module.
Turns of different modules never share state.  Scheduling: a module gets an
llm slot when one is free, lowest matched-fraction first, round robin.
"""
from __future__ import annotations
import argparse, json, os, re, sqlite3, sys, tarfile, io, threading, time, traceback
from concurrent.futures import ThreadPoolExecutor
from ray.util.scheduling_strategies import NodeAffinitySchedulingStrategy
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE / "loop"))
import ray
import chia
from chia.base.ChiaFunction import ChiaFunction, get
from chia.models.claude import ClaudeCodeLLM, RateLimitError
from chia.base.tools.BashTool import BashTool
from chia.trace import MetricsLogger
from chia.trace.profiler import start_collector
from db import LoopDB, pack_module_dir, unpack_module_dir

MODEL_ID = os.environ.get("BOOMCPP_MODEL", "claude-opus-5-5")
EFFORT = os.environ.get("BOOMCPP_EFFORT", "medium")       # high effort made Opus think into the output cap without writing (2026-10-06)
MAX_LLM = int(os.environ.get("BOOMCPP_MAX_LLM", "6"))
CPP_RES = os.environ.get("BOOMCPP_CPP_RESOURCE", "cpp")          # "cpp" on boomcpp clusters; e.g. "gem5" to borrow alignment nodes
CPP_PER_TURN = float(os.environ.get("BOOMCPP_CPP_PER_EVAL", "4"))  # units of CPP_RES per turn (cpp counts cores; gem5 is 1/node -> use 0.2)
# ---- configuration dimension: BOOMCPP_CONFIG=<name> reads configs/<name>/{modules.yaml,specs,corpus.json,modules,rtl} (pipeline outputs);
# unset = the legacy MediumBoomV3 layout at the repo root.  BOOMCPP_DONOR=<name> seeds empty module DBs from that config's
# frozen models of the same Chisel class (conversion loop).
CONFIG = os.environ.get("BOOMCPP_CONFIG", "")
DONOR = os.environ.get("BOOMCPP_DONOR", "")
CONFIGS_DIR = Path(os.environ.get("BOOMCPP_CONFIGS_DIR") or (HERE / "configs"))   # absolute head path as a Ray job (the working_dir copy excludes rtl/)
def _cfg_paths(name: str) -> dict:
    d = CONFIGS_DIR / name
    if name and (d / "modules.yaml").exists():
        return {"manifest": d / "modules.yaml", "specs": d / "specs", "corpus": d / "corpus.json", "modules": d / "modules", "rtl": d / "rtl" / "verilog", "prefix": f"boomcpp-traces/v2/{name}"}
    return {"manifest": HERE / "modules.yaml", "specs": HERE / "traces/specs", "corpus": HERE / "traces/corpus_v1.json", "modules": HERE / "modules", "rtl": None, "prefix": "boomcpp-traces/v1"}
CFG = _cfg_paths(CONFIG); DONOR_CFG = _cfg_paths(DONOR) if DONOR else None
TREE_OVERLAY = os.environ.get("BOOMCPP_TREE_OVERLAY", "")        # dir whose kernel/harness/tools/Makefile replace the repo's in workspaces
BUCKET = os.environ.get("BOOMCPP_TRACE_BUCKET", ""); PREFIX = os.environ.get("BOOMCPP_TRACE_PREFIX") or CFG["prefix"]   # S3 bucket + prefix of the golden traces
LOOPS_DIR = Path(os.environ.get("BOOMCPP_LOOPS_DIR") or (HERE / "loops" / CONFIG if CONFIG else HERE / "loops"))   # set absolute when run as a Ray job (working_dir is a temp copy)
WS_ROOT = "/home/ray/boomcpp_ws"
CACHE_ROOT = "/home/ray/boomcpp_trace_cache" + (f"/{CONFIG}" if CONFIG else "")   # per configuration: Medium and Mega traces share bench names
CHIPYARD = Path(os.environ.get("BOOMCPP_CHIPYARD", str(HERE / "chipyard")))   # head path; boomcpp/chipyard is a symlink excluded from the upload

# Ship THIS chia to every worker (as gem5_align_loop.py does): the images bake
# their own chia and ClaudeCodeLLM/RateLimitError/ChiaFunction must match the head's.
_CHIA_PKG = next(Path(p).resolve() for p in chia.__path__ if Path(p).is_dir() and (Path(p) / "base").is_dir())
RUNTIME_ENV = {"py_modules": [str(_CHIA_PKG)]}   # no "excludes" here: the job submission sets it and Ray refuses to merge duplicate keys

# ---------------------------------------------------------------- payloads
def tree_tarball() -> bytes:
    """The parts of boomcpp a workspace needs (small: kernel, harness, tools, Makefile, specs, prompts)."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tf:
        for rel in ("kernel", "harness", "tools", "tests", "loop", "Makefile", "docs"):
            p = HERE / rel
            if p.exists(): tf.add(p, arcname=rel, filter=lambda ti: None if "__pycache__" in ti.name or ti.name.endswith(".pyc") else ti)
        # the configuration's manifest, specs and corpus at the legacy locations the Makefile/generators expect
        # (realpath: a derived configuration such as medium_v2 symlinks these to its base; tarfile would ship the dangling link)
        tf.add(os.path.realpath(CFG["manifest"]), arcname="modules.yaml"); tf.add(os.path.realpath(CFG["specs"]), arcname="traces/specs"); tf.add(os.path.realpath(CFG["corpus"]), arcname="traces/corpus_v1.json")
        # optional overlay (BOOMCPP_TREE_OVERLAY=<dir>): e.g. a speed-loop tree's kernel/harness/tools/Makefile; later tar
        # entries win on extraction, so these replace the repo's files in every workspace
        if TREE_OVERLAY:
            for rel in ("kernel", "harness", "tools", "tests", "docs", "Makefile", "THREADS"):
                p = Path(TREE_OVERLAY) / rel
                if p.exists(): tf.add(p, arcname=rel, filter=lambda ti: None if "__pycache__" in ti.name or ti.name.endswith(".pyc") else ti)
        # read-only RTL reference for the agent: BOOM v3 Chisel + rocket pieces + the tapped modules' generated Verilog
        tf.add(CHIPYARD / "generators/boom/src/main/scala/v3", arcname="rtl/boom-v3")
        for f in ("ICache.scala", "TLB.scala", "PTW.scala", "Frontend.scala"):
            p = CHIPYARD / "generators/rocket-chip/src/main/scala/rocket" / f
            if p.exists(): tf.add(p, arcname=f"rtl/rocket/{f}")
        gen = CFG["rtl"] or (CHIPYARD / "sims/verilator/generated-src/chipyard.harness.TestHarness.CkptMediumBoomV3HumanCommitLogTMAConfig/gen-collateral")
        for m in manifest().values():
            p = gen / f"{m['module']}.sv"
            if p.exists(): tf.add(p, arcname=f"rtl/verilog/{m['module']}.sv")
        if DONOR_CFG:      # the donor configuration's Verilog of the same modules, for side-by-side reading during conversion
            dgen = DONOR_CFG["rtl"] or (CHIPYARD / "sims/verilator/generated-src/chipyard.harness.TestHarness.CkptMediumBoomV3HumanCommitLogTMAConfig/gen-collateral")
            for m in donor_manifest().values():
                p = dgen / f"{m['module']}.sv"
                if p.exists(): tf.add(p, arcname=f"rtl/verilog_{DONOR}/{m['module']}.sv")
        # test-harness side (for the `harness` pseudo-module): generated harness Verilog, blackbox C++/V, fesvr/HTIF
        for f in ("TestDriver.v", "TestHarness.sv", "ChipTop.sv", "SerialRAM.sv", "UARTAdapter.sv", "GenericDigitalInIOCell.v", "GenericDigitalOutIOCell.v", "EICG_wrapper.v",
                  "AsyncResetSynchronizerShiftReg_w1_d3_i0.sv", "ResetSynchronizerShiftReg_w1_d3_i0.sv", "ResetCatchAndSync_d3.sv", "SimDRAM.v", "SimTSI.v", "SimUART.v",
                  "SimDRAM.cc", "mm.cc", "mm.h", "SimTSI.cc", "SimUART.cc", "testchip_tsi.cc", "testchip_tsi.h", "testchip_htif.cc", "testchip_htif.h", "uart.cc", "uart.h"):
            for base in (gen, CHIPYARD / "generators/testchipip/src/main/resources/testchipip/csrc", CHIPYARD / "generators/testchipip/src/main/resources/testchipip/vsrc", CHIPYARD / "generators/rocket-chip/src/main/resources/vsrc"):
                p = base / f
                if p.exists(): tf.add(p, arcname=f"rtl/harness/{f}"); break
        fesvr = CHIPYARD / "toolchains/riscv-tools/riscv-isa-sim/fesvr"
        for f in ("htif.cc", "htif.h", "elfloader.cc", "elfloader.h", "memif.cc", "memif.h", "tsi.cc", "tsi.h", "elf.h", "context.h", "syscall.cc", "syscall.h", "device.cc", "device.h", "htif_pthread.cc", "htif_pthread.h"):
            p = fesvr / f
            if p.exists(): tf.add(p, arcname=f"rtl/harness/fesvr/{f}")
    return buf.getvalue()

def manifest() -> dict:
    import yaml
    return {m["id"]: m for m in yaml.safe_load(open(CFG["manifest"]))["modules"]}

def donor_manifest() -> dict:
    import yaml
    return {m["id"]: m for m in yaml.safe_load(open(DONOR_CFG["manifest"]))["modules"]} if DONOR_CFG else {}

def corpus() -> dict:
    if not CFG["corpus"].exists(): print(f"[manager] WARNING: no corpus at {CFG['corpus']} (pipeline bundle stage not run yet)", file=sys.stderr); return {"train": {}, "holdout": {}}
    return json.loads(CFG["corpus"].read_text())

def base_class(module: str) -> str: return re.sub(r"_\d+$", "", module)

def _spec_ports(specs_dir: Path, module: str) -> dict | None:
    p = Path(specs_dir) / f"{module}.ports.json"
    return json.loads(p.read_text()) if p.exists() else None

def donor_for(module_id: str, m: dict) -> dict | None:
    """The donor config's frozen model of the same Chisel class: same id if it exists, else the class sibling whose
    port names overlap most (firtool's _N suffixes shift between configurations, so never match on the suffixed name)."""
    if not DONOR_CFG: return None
    dman = donor_manifest(); mine = _spec_ports(CFG["specs"], m["module"]) if m["role"] != "harness" else _spec_ports(CFG["specs"], m["ports_spec"])
    cands = [e for e in dman.values() if base_class(e["module"]) == base_class(m["module"]) and e["role"] == m["role"] and (DONOR_CFG["modules"] / e["id"] / "model.hh").exists()]
    if not cands: return None
    def names(spec): return {p["name"] for p in spec["inputs"]} | {p["name"] for p in spec["outputs"]} if spec else set()
    def score(e):
        th = _spec_ports(DONOR_CFG["specs"], e["module"] if e["role"] != "harness" else e["ports_spec"]); a, b = names(mine), names(th)
        return (e["id"] == module_id, len(a & b) / max(1, len(a | b)))
    best = max(cands, key=score)
    dspec = _spec_ports(DONOR_CFG["specs"], best["module"] if best["role"] != "harness" else best["ports_spec"])
    return {"id": best["id"], "module": best["module"], "config": DONOR, "blob": pack_module_dir(DONOR_CFG["modules"] / best["id"]), "spec": dspec, "my_spec": mine, "overlap": score(best)[1]}

def port_diff_text(a: dict | None, b: dict | None, limit: int = 70) -> str:
    """Human-readable port differences donor (a) -> target (b)."""
    if not a or not b: return "(spec missing)"
    def flat(s): return {p["name"]: (d, p["width"]) for d, ps in (("in", s["inputs"]), ("out", s["outputs"])) for p in ps}
    fa, fb = flat(a), flat(b); lines = []
    for n in sorted(set(fb) - set(fa)): lines.append(f"+ {fb[n][0]:3} {n} [{fb[n][1]}]")
    for n in sorted(set(fa) - set(fb)): lines.append(f"- {fa[n][0]:3} {n} [{fa[n][1]}]")
    for n in sorted(set(fa) & set(fb)):
        if fa[n][1] != fb[n][1]: lines.append(f"~ {fb[n][0]:3} {n} width {fa[n][1]} -> {fb[n][1]}")
    head = f"{len(fa)} donor ports, {len(fb)} target ports: {sum(1 for l in lines if l[0]=='+')} added, {sum(1 for l in lines if l[0]=='-')} removed, {sum(1 for l in lines if l[0]=='~')} widened/narrowed"
    if len(lines) > limit: lines = lines[:limit] + [f"... {len(lines) - limit} more (compare traces/specs/{b['module']}.ports.json with the donor's)"]
    return head + ("\n" + "\n".join(lines) if lines else "\n(identical port lists)")

def _cfg_params(P: dict, name: str) -> dict:
    """params.yaml entry for a configuration name; derived configurations (medium_fast, mega_v78, medium_v2) fall back to
    the base name before the first underscore (2026-10-12: the Medium<->Mega conversions name their donors/targets that way)."""
    name = name or "medium"
    return P.get(name) or P.get(name.split("_")[0]) or {}

def params_line(name: str) -> str:
    """One line of the configuration's size parameters for the prompt header."""
    import yaml
    p = CONFIGS_DIR / "params.yaml"
    P = _cfg_params(yaml.safe_load(p.read_text()), name) if p.exists() else {}
    if not P: return "see configs/params.yaml"
    i = P.get("issue", {})
    return (f"{P.get('mixin')}: fetchWidth {P.get('fetchWidth')}, decodeWidth {P.get('decodeWidth')}, {P.get('numRobEntries')} ROB entries, "
            f"{P.get('numIntPhysRegisters')}/{P.get('numFpPhysRegisters')} int/fp phys regs, {P.get('numLdqEntries')}/{P.get('numStqEntries')} LDQ/STQ, "
            f"issue mem/int/fp {i.get('mem', {}).get('width')}/{i.get('int', {}).get('width')}/{i.get('fp', {}).get('width')}, {P.get('numFetchBufferEntries')} fetch-buffer entries, "
            f"{P.get('ftqEntries')} FTQ entries, {P.get('frontendBanks')} frontend bank(s), dcache {P.get('dcache', {}).get('nWays')}-way/{P.get('dcache', {}).get('nMSHRs')} MSHRs, {P.get('systemBusWidthBits')}-bit system bus")

def param_table(donor: str, target: str) -> str:
    import yaml
    p = CONFIGS_DIR / "params.yaml"
    if not p.exists(): return "(configs/params.yaml missing)"
    P = yaml.safe_load(p.read_text()); a, b = _cfg_params(P, donor), _cfg_params(P, target)
    rows = [f"{'parameter':28} {donor:>14} {target:>14}"]
    for k in b:
        if k == "mixin": continue
        va, vb = a.get(k), b.get(k)
        if isinstance(vb, dict): rows += [f"{k + '.' + kk:28} {str(va.get(kk) if isinstance(va, dict) else '?'):>14} {str(vv):>14}" + ("   <-- changed" if (va or {}).get(kk) != vv else "") for kk, vv in vb.items()]
        else: rows.append(f"{k:28} {str(va):>14} {str(vb):>14}" + ("   <-- changed" if va != vb else ""))
    return "\n".join(rows)

def benches(split: str, exclude_ckpt=False, groups: list[str] | None = None) -> list[str]:
    """Benches of a corpus split; `groups` restricts to named corpus groups (e.g. ubench_seed) while
    the rest of the corpus is still being traced."""
    return [n for g, names in corpus()[split].items() if not (exclude_ckpt and g == "ckpt") and (not groups or g in groups) for n in names]

# Checkpoint windows: their program is the Linux checkpoint image (<name>.fesvr.elf, ~1.6 GB) in the checkpoint bucket, not a
# bench.elf next to the traces.  bench_url() maps "bench.elf" of a ckpt bench to that key so every fetcher (module loops,
# speed loop, standalone runs) gets it under the usual name; run_soc then takes the ROI plusargs from the bench's run.json.
CKPT_BUCKET = os.environ.get("BOOMCPP_CKPT_BUCKET", "")   # optional: S3 bucket of checkpoint ELFs (corpus group "ckpt")
_CKPT_KEYS: dict = {}
def ckpt_benches() -> set:
    return {n for split in ("train", "holdout") for g, names in corpus()[split].items() if g == "ckpt" for n in names}
def ckpt_elf_key(s3, bench: str) -> str | None:
    if not _CKPT_KEYS:
        for page in s3.get_paginator("list_objects_v2").paginate(Bucket=CKPT_BUCKET):
            for o in page.get("Contents", []):
                if o["Key"].endswith(".fesvr.elf"): _CKPT_KEYS[Path(o["Key"]).name[:-len(".fesvr.elf")]] = o["Key"]
    return _CKPT_KEYS.get(bench)
def bench_url(s3, bench: str, fn: str, expires: int = 3 * 86400) -> str | None:
    if fn == "bench.elf" and bench in ckpt_benches():
        key = ckpt_elf_key(s3, bench)
        if key is None: return None
        return s3.generate_presigned_url("get_object", Params={"Bucket": CKPT_BUCKET, "Key": key}, ExpiresIn=expires)
    return s3.generate_presigned_url("get_object", Params={"Bucket": BUCKET, "Key": f"{PREFIX}/{bench}/{fn}"}, ExpiresIn=expires)

def presigned_gets(s3, module_id: str, bench_list: list[str], extra: tuple = ()) -> dict:
    out = {}
    for b in bench_list:
        out[b] = {fn: u for fn in ("run.json", f"{module_id}.bct", *extra) if (u := bench_url(s3, b, fn)) is not None}
    return out

# ---------------------------------------------------------- worker side
class WorkspaceBash(BashTool):
    """Bash tool living in one module workspace on a cpp worker.  git commit is
    blocked (the loop records model.hh itself); paths outside the workspace are
    the agent's problem but the tree there is read-only for it in practice."""
    def run_command(self, command: str) -> str:
        if "git commit" in command or "git push" in command: return "BLOCKED: no git here; the loop records your model.hh."
        return super().run_command(command)

@ChiaFunction(resources={CPP_RES: CPP_PER_TURN})
def prepare_workspace(ws: str, tree: bytes, module_id: str, module: str, model_src: str, urls: dict, bench_list: list[str], child_ids: list[str] | None = None, trace_id: str | None = None, extra_files: list[str] | None = None) -> dict:
    """Unpack the tree, write the parent model, fetch traces into the node cache, generate the port header."""
    import subprocess, shutil
    p = Path(ws); shutil.rmtree(p, ignore_errors=True); p.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(tree), mode="r:gz") as tf: tf.extractall(p)
    md = p / "modules" / module_id; unpack_module_dir(model_src, md)
    (p / "urls.json").write_text(json.dumps(urls))
    r = subprocess.run([sys.executable, str(p / "harness/fetch_traces.py"), "--module", trace_id or module_id, "--cache", CACHE_ROOT, "--urls-json", str(p / "urls.json"), "--bench", *bench_list, *(["--extra", *extra_files] if extra_files else [])], capture_output=True, text=True)
    traces = [l for l in r.stdout.splitlines() if l and not l.startswith("#")]
    for cid in (child_ids or []):   # parents: the children's traces (replay stubs + input checks) live next to the parent's
        rc = subprocess.run([sys.executable, str(p / "harness/fetch_traces.py"), "--module", cid, "--cache", CACHE_ROOT, "--urls-json", str(p / "urls.json"), "--bench", *bench_list], capture_output=True, text=True)
        r.stderr += rc.stderr
    (p / "train_traces.txt").write_text("\n".join(traces) + "\n")
    z = subprocess.run(["bash", str(p / "harness/ensure_zstd.sh")], capture_output=True, text=True); zstd_dir = (z.stdout.strip().splitlines() or ["system"])[-1]
    (p / "zstd_dir.txt").write_text(zstd_dir)
    subprocess.run([sys.executable, "-m", "pip", "install", "-q", "--user", "zstandard", "pyyaml"], capture_output=True, text=True)
    targets = [f"build/{module}_ports.hh", "build/trace.o"]
    if child_ids:
        import yaml as _y; man = {x["id"]: x for x in _y.safe_load(open(p / "modules.yaml"))["modules"]}
        targets += [f"build/{man[c]['module']}_ports.hh" for c in child_ids] + [f"build/{module_id}_composite.hh"]
    b = subprocess.run(["make", f"PY={sys.executable}", f"ZSTD_DIR={zstd_dir}", *targets], cwd=p, capture_output=True, text=True)
    # convenience target for the agent
    comp = "--composite " if child_ids else ""
    if child_ids:
        # composite evaluations read every child's trace too and run at ~40K cyc/s: the full set takes longer than
        # the tool timeout, so the local script defaults to a 3-trace smoke subset; `--all` runs everything.
        (p / "smoke_traces.txt").write_text("\n".join(traces[:3]) + "\n")
        (p / "eval-local.sh").write_text(f"#!/bin/bash\n# composite module: default = 3 smoke traces (smoke_traces.txt); pass --all for every training trace\n"
            f"cd {p}\nif [ \"$1\" = --all ]; then shift; T=$(cat train_traces.txt); else T=$(cat smoke_traces.txt); fi\n"
            f"ZSTD_DIR={zstd_dir} {sys.executable} loop/evaluate.py --module {module_id} --composite --traces $T --jobs 4 \"$@\"\n")
    else:
        (p / "eval-local.sh").write_text(f"#!/bin/bash\n# build + evaluate modules/{module_id}/model.hh on the training traces\ncd {p} && ZSTD_DIR={zstd_dir} {sys.executable} loop/evaluate.py --module {module_id} --traces $(cat train_traces.txt) --jobs 4 \"$@\"\n")
    os.chmod(p / "eval-local.sh", 0o755)
    return {"ok": b.returncode == 0 and len(traces) == len(bench_list), "n_traces": len(traces), "fetch_log": r.stderr[-4000:], "build_log": (b.stdout + b.stderr)[-4000:],
            "node_id": ray.get_runtime_context().get_node_id()}

@ChiaFunction(resources={CPP_RES: CPP_PER_TURN})
def official_eval(ws: str, module_id: str, trace_list: list[str], window: int = 8, composite: bool = False) -> dict:
    import subprocess
    p = Path(ws)
    env = dict(os.environ); env["ZSTD_DIR"] = (p / "zstd_dir.txt").read_text().strip() if (p / "zstd_dir.txt").exists() else "system"
    r = subprocess.run([sys.executable, str(p / "loop/evaluate.py"), "--module", module_id, *(["--composite"] if composite else []), "--traces", *trace_list, "--jobs", "4", "--window", str(window), "--build-dir", str(p / "build" / "official")],
                       cwd=p, capture_output=True, text=True, timeout=4 * 3600, env=env)
    sj = p / "build" / "official" / f"eval_{module_id}.score.json"
    score = json.loads(sj.read_text()) if sj.exists() else None
    return {"rc": r.returncode, "score": score, "stdout": r.stdout[-4000:], "stderr": r.stderr[-30000:], "model_src": pack_module_dir(p / "modules" / module_id)}

@ChiaFunction(resources={CPP_RES: 0.01})
def read_model(ws: str, module_id: str) -> str:
    return (Path(ws) / "modules" / module_id / "model.hh").read_text()

# ---------------------------------------------------- rate-limit holds (as in gem5_align_loop.py)
@ray.remote(num_cpus=0, resources={"llm": 1})
def hold_llm_slot(node_id: str, until_ts: float) -> str:
    """Occupy one llm unit on a rate-limited container until its reset time."""
    import time as _t
    while _t.time() < until_ts: _t.sleep(min(60, max(1, until_ts - _t.time())))
    return node_id

_held: dict = {}
def hold_rate_limited(exc, log) -> bool:
    cause = getattr(exc, "cause", exc)
    if not isinstance(cause, RateLimitError): return False
    nid = cause.node_id; until = cause.reset_time.timestamp() if hasattr(cause.reset_time, "timestamp") else time.time() + 3600
    if _held.get(nid, 0) > time.time(): return True
    _held[nid] = until
    # the limit is per container account, so hold EVERY llm unit of the node (2 per container): holding one left the other
    # unit open and the next turn landed there and died the same way (fpu_exe_unit_1, 2026-10-08 04:35)
    units = 1
    try: units = int(next(n for n in ray.nodes() if n["NodeID"] == nid)["Resources"].get("llm", 1))
    except Exception: pass
    log(f"[llm-hold] node {nid[:12]} rate-limited until {datetime.fromtimestamp(until).strftime('%H:%M')}; holding its {units} llm unit(s)")
    for _ in range(units): hold_llm_slot.options(scheduling_strategy=NodeAffinitySchedulingStrategy(node_id=nid, soft=False)).remote(nid, until)
    return True

# ------------------------------------------------------------- the turn
def history_block(db: LoopDB) -> str:
    rows = db.history(20)
    if not rows: return "(no previous entries)"
    lines = ["iter  entry         parent        build  matched/total        traces  cyc/s     summary"]
    for r in rows:
        lines.append(f"{r['iteration']:>4}  {r['entry_id']:<12}  {str(r['parent_id'] or '-'):<12}  {'ok ' if r['build_ok'] else 'FAIL'}  {r['matched_cycles']:>9}/{r['cycles_total']:<9}  {r['traces_matched']:>2}/{r['traces_total']:<2}  {int(r['cycles_per_second'] or 0):>8}  {(r['changes_summary'] or '')[:70]}")
    return "\n".join(lines)

def extra_train_path(module_id: str) -> Path: return LOOPS_DIR / module_id / "extra_train.json"
def load_extra_train(module_id: str) -> list[str]:
    p = extra_train_path(module_id); return json.loads(p.read_text()) if p.exists() else []
def promote_holdout_failures(module_id: str, hold: dict, log) -> list[str]:
    """Holdout traces that mismatched become training traces for this module (design rule)."""
    fails = [Path(t["trace"]).parent.name for t in hold.get("per_trace", []) if not t["ok"]]
    cur = load_extra_train(module_id); new = [b for b in fails if b not in cur]
    if new:
        extra_train_path(module_id).parent.mkdir(parents=True, exist_ok=True)
        extra_train_path(module_id).write_text(json.dumps(cur + new)); log(f"[{module_id}] promoted holdout failures to training: {new}")
    return cur + new

def run_turn(module_id: str, man: dict, tree_ref, prompt_tpl: str, s3, train: list[str], holdout: list[str], llm_lock: threading.Semaphore, log, metrics: MetricsLogger | None = None, force_agent: bool = False, note: str = "") -> None:
    t_turn = time.time()
    m = man[module_id]; module = m["module"]
    child_ids = list(m.get("children", [])) if m["role"] == "parent" else []
    composite = bool(child_ids)
    trace_id = m.get("trace_module", module_id)              # harness pseudo-module replays the DigitalTop trace
    extra_files = ["bench.elf"] if m["role"] == "harness" else []
    extra = load_extra_train(module_id)
    train = train + [b for b in extra if b not in train]          # promoted holdout failures
    holdout = [b for b in holdout if b not in train]
    db = LoopDB(LOOPS_DIR / module_id / "loop.db"); it = db.next_iteration()
    parent = db.best(1); parent = parent[0] if parent else None
    skeleton = CFG["modules"] / module_id / "model.hh"
    donor = donor_for(module_id, m) if (DONOR and not parent) else None
    if m["role"] == "harness":
        default_skel_h = (f'#pragma once\n#include "kernel/module.hh"\n#include "TestHarness_ports.hh"\n// Test-harness model: ports.in = what the SoC (DigitalTop) drives, ports.out = what the harness drives into it.\n'
                          f'// boomcpp::trace_context().dir + "/bench.elf" is the program (+loadmem image) for the current trace.\nstruct TestHarnessModel : boomcpp::Module<TestHarnessPorts> {{\n  void init() override {{}}\n  void evaluate() override {{}}\n  void latch() override {{}}\n}};\n')
    default_skel = default_skel_h if m["role"] == "harness" else (f'#pragma once\n#include "{module_id}_composite.hh"\n// {module} ({module_id}) GLUE model: everything in the module that is not inside a tapped child.\nstruct {module}Model : {module}Composite {{\n  void init() override {{}}\n  void evaluate() override {{}}\n  void latch() override {{}}\n}};\n' if composite else
                    f'#pragma once\n#include "kernel/module.hh"\n#include "{module}_ports.hh"\nstruct {module}Model : boomcpp::Module<{module}Ports> {{\n  void init() override {{}}\n  void evaluate() override {{}}\n  void latch() override {{}}\n}};\n')
    model_src = parent["source_blob"] if parent else (donor["blob"] if donor else (pack_module_dir(skeleton.parent) if skeleton.exists() else default_skel))
    if donor: log(f"[{module_id}] donor: {donor['id']} ({donor['module']}, {DONOR}; port-name overlap {donor['overlap']:.2f})")
    ws = f"{WS_ROOT}/{module_id}/iter{it}"
    log(f"[{module_id}] iter {it}: parent={parent['entry_id'] if parent else 'skeleton'} preparing {ws}")
    urls = presigned_gets(s3, trace_id, train, tuple(extra_files))
    for cid in child_ids:
        for b, d in presigned_gets(s3, cid, train).items(): urls[b].update(d)
    prep = get(prepare_workspace.chia_remote(ws, tree_ref, module_id, module, model_src, urls, train, child_ids, trace_id, extra_files))
    pin = NodeAffinitySchedulingStrategy(node_id=prep["node_id"], soft=False)   # workspace, bash tool and eval must share a node
    if not prep["ok"]:
        log(f"[{module_id}] workspace prep failed: {prep['fetch_log'][-500:]} {prep['build_log'][-500:]}"); db.log(it, "prep failed"); return
    traces = [f"{CACHE_ROOT}/{b}/{trace_id}.bct" for b in train]
    comp_block = ""
    if m["role"] == "harness":
        comp_block = (HERE / "loop/prompts/harness_block.md").read_text()
    if composite:
        kids = ", ".join(f"kids.{man[c]['instance_path'].split('.')[-1]} ({man[c]['module']}, {man[c]['id']})" for c in child_ids)
        comp_block = (HERE / "loop/prompts/composite_block.md").read_text().format(module=module, module_id=module_id, kids=kids)
    if donor:
        comp_block += "\n" + (HERE / "loop/prompts/conversion_block.md").read_text().format(donor_config=DONOR, config=CONFIG, base_class=base_class(module), donor_id=donor["id"], donor_module=donor["module"],
                                                                                          module_id=module_id, module=module, param_table=param_table(DONOR, CONFIG), port_diff=port_diff_text(donor["spec"], donor["my_spec"]))
    if note: comp_block += f"\n## Additional instruction for this turn\n{note}\n"
    prompt = prompt_tpl.format(module_id=module_id, module=module, instance_path=m["instance_path"], composite_block=comp_block, rtl_config=(CONFIG or "medium").capitalize() + "BoomV3", params_line=params_line(CONFIG),
                               chisel_files=f"{ws}/rtl/boom-v3 (BOOM v3 Chisel; grep for 'class {module}'), {ws}/rtl/rocket (ICache/TLB/PTW)",
                               verilog_file=f"{ws}/rtl/verilog/{module}.sv",
                               ports_json=f"traces/specs/{module}.ports.json", workspace=ws, python=sys.executable, n_train=len(train), train_cycles="(see eval output)",
                               history=history_block(db), parent_block=((f"entry {parent['entry_id']}: matched {parent['matched_cycles']}/{parent['cycles_total']} cycles, {parent['traces_matched']}/{parent['traces_total']} traces. Summary: {parent['changes_summary']}" if parent else "none: you start from the skeleton model.hh") + (f"\nTraining now also includes holdout traces this model FAILED: {extra}. They are in train_traces.txt; ./eval-local.sh shows the first mismatch in each." if extra else "")))
    # The bash tool actor reserves CPP_PER_TURN units on the workspace node for the whole agent turn.  It is created only
    # AFTER the llm slot is acquired (below): creating it first let dozens of waiting turns hold most of the cpp pool
    # while other turns' pre-check evaluations starved on the same nodes (deadlock, Mega run 2026-10-07 07:32).
    bash = None
    def make_bash(): return WorkspaceBash(name=f"ws_bash_{module_id.replace('.', '_')}_{it}", work_dir=ws, timeout_seconds=1800, task_options={"resources": {CPP_RES: CPP_PER_TURN}, "scheduling_strategy": pin})
    llm = ClaudeCodeLLM(model=MODEL_ID, timeout_seconds=3 * 3600, logging_name=f"boomcpp-{module_id}", projects_cwd=None, extra_cli_args=["--effort", EFFORT])
    summary = ""; success = False; llm_log = ""; t_llm = time.time()
    already = bool(parent) and parent["build_ok"] and parent["traces_matched"] == parent["traces_total"] == len(train) and parent["cycles_total"] > 0
    if parent and parent["build_ok"] and parent["traces_matched"] == parent["traces_total"] and parent["traces_total"] != len(train) and not already:
        # training set changed (new corpus groups): rescore the parent model on it before spending an agent turn
        pre = get(official_eval.options(scheduling_strategy=pin).chia_remote(ws, module_id, traces, 8, composite))
        ps = pre["score"]
        if ps and ps["traces_matched"] == ps["traces"]:
            already = True; log(f"[{module_id}] parent model already matches the new {len(train)}-trace training set (rescored)")
        else:
            log(f"[{module_id}] parent model fails the new training set ({ps['traces_matched'] if ps else '?'}/{len(train)}): agent turn")
            if ps is None: log(f"[{module_id}] pre-check produced no score; eval tail: {(pre.get('stdout','') + pre.get('stderr',''))[-1500:]}")
    if donor and not already and not force_agent:
        # a donor model may already be exact for this configuration (same ports, same parameters): check before spending a turn
        pre = get(official_eval.options(scheduling_strategy=pin).chia_remote(ws, module_id, traces, 8, composite))
        ps = pre["score"]
        if ps and ps["traces_matched"] == ps["traces"] and ps["traces"] == len(train):
            already = True; summary = f"donor {donor['id']} ({DONOR}) matches {CONFIG} as-is"; log(f"[{module_id}] donor model already matches all {len(train)} training traces: skipping the agent")
        else: log(f"[{module_id}] donor model: {ps['traces_matched'] if ps else 'no score'}/{len(train)} traces; conversion turn")
    if already and force_agent: already = False; log(f"[{module_id}] parent matches, but --force-agent: agent turn")
    if already:
        log(f"[{module_id}] parent already matches all {len(train)} training traces: skipping the agent, running holdout only")
        summary = summary or f"holdout-only pass from {parent['entry_id']}"
    with (llm_lock if not already else threading.Semaphore(1)):
        if already: pass
        else:
          try:
            bash = make_bash()
            cli = get(llm.prompt.options(resources={"llm": 1.0}).chia_remote(llm, prompt, [bash]))
            success = cli.success; llm_log = cli.stream_result or ""
            summary = (cli.result or "")[-2000:]
          except Exception as e:
            if hold_rate_limited(e, log): log(f"[{module_id}] turn abandoned (rate limit); will be retried by the scheduler")
            else: log(f"[{module_id}] LLM turn failed: {type(e).__name__}: {str(e)[:300]}")
    llm_s = time.time() - t_llm
    if bash is not None:
        try: bash.stop()            # releases the tool-server actor and its cpp units (leaking them wedged the pool, 2026-10-06)
        except Exception as e: log(f"[{module_id}] bash tool stop failed: {e}")
    (LOOPS_DIR / module_id / f"iter{it}").mkdir(parents=True, exist_ok=True)
    (LOOPS_DIR / module_id / f"iter{it}" / "llm.log").write_text(llm_log); (LOOPS_DIR / module_id / f"iter{it}" / "prompt.md").write_text(prompt)
    ev = get(official_eval.options(scheduling_strategy=pin).chia_remote(ws, module_id, traces, 8, composite))
    (LOOPS_DIR / module_id / f"iter{it}" / "eval.stderr").write_text(ev["stderr"])
    score = ev["score"] or {"traces": len(traces), "traces_matched": 0, "cycles_total": 0, "matched_cycles_total": 0, "cycles_per_second": 0, "per_trace": []}
    build_ok = ev["score"] is not None
    hold = None; frozen = 0
    if build_ok and score["traces_matched"] == score["traces"] and holdout:
        hurls = presigned_gets(s3, trace_id, holdout, tuple(extra_files))
        for cid in child_ids:
            for b, d in presigned_gets(s3, cid, holdout).items(): hurls[b].update(d)
        get(prepare_workspace.options(scheduling_strategy=pin).chia_remote(ws + "_holdout", tree_ref, module_id, module, ev["model_src"], hurls, holdout, child_ids, trace_id, extra_files))
        hev = get(official_eval.options(scheduling_strategy=pin).chia_remote(ws + "_holdout", module_id, [f"{CACHE_ROOT}/{b}/{trace_id}.bct" for b in holdout], 8, composite))
        hold = hev["score"]; frozen = int(bool(hold) and hold["traces_matched"] == hold["traces"])
        if hold and not frozen: promote_holdout_failures(module_id, hold, log)
    eid = db.insert(module_id=module_id, iteration=it, parent_id=parent["entry_id"] if parent else None, model_name=MODEL_ID, source_diff="", source_blob=ev["model_src"],
                    build_ok=int(build_ok), build_log=ev["stdout"][-4000:], matched_cycles=score["matched_cycles_total"], cycles_total=score["cycles_total"], traces_matched=score["traces_matched"],
                    traces_total=score["traces"], cycles_per_second=score["cycles_per_second"], per_trace=score["per_trace"], holdout_json=hold, frozen=frozen, changes_summary=summary[-600:], llm_session=getattr(llm, "_session_id", ""))
    db.record_corpus(eid, [{"bench": Path(t["trace"]).parent.name, "split": "train", "cycles": t["cycles"], "matched": t["matched"], "ok": t["ok"]} for t in score["per_trace"]])
    log(f"[{module_id}] iter {it} -> {eid}: build={'ok' if build_ok else 'FAIL'} matched={score['matched_cycles_total']}/{score['cycles_total']} traces={score['traces_matched']}/{score['traces']}" + (f" holdout={hold['traces_matched']}/{hold['traces']}" if hold else "") + (" FROZEN" if frozen else "") + f" [llm {llm_s/60:.1f} min, turn {(time.time()-t_turn)/60:.1f} min]")
    if metrics is not None:
        tag = module_id
        metrics.log_scalar(f"{tag}/matched_fraction", score["matched_cycles_total"] / max(1, score["cycles_total"]), step=it)
        metrics.log_scalar(f"{tag}/traces_matched", score["traces_matched"], step=it)
        metrics.log_scalar(f"{tag}/cycles_per_second", score["cycles_per_second"] or 0, step=it)
        metrics.log_scalar(f"{tag}/build_ok", float(build_ok), step=it)
        metrics.log_scalar(f"{tag}/llm_seconds", llm_s, step=it)
        metrics.log_scalar(f"{tag}/turn_seconds", time.time() - t_turn, step=it)
        metrics.log_scalar(f"{tag}/frozen", float(frozen), step=it)
        if hold: metrics.log_scalar(f"{tag}/holdout_traces_matched", hold["traces_matched"], step=it)
        metrics.flush()

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--modules", nargs="*", help="manifest ids (default: all role=loop)")
    ap.add_argument("--max-turns", type=int, default=1000, help="total turns across modules")
    ap.add_argument("--no-ckpt", action="store_true", help="exclude checkpoint windows from train/holdout")
    ap.add_argument("--max-llm", type=int, default=MAX_LLM)
    ap.add_argument("--train-groups", nargs="*", default=None, help="corpus train groups to use (default all), e.g. ubench_seed")
    ap.add_argument("--holdout-groups", nargs="*", default=None, help="corpus holdout groups (default all); pass with no values to disable holdout")
    ap.add_argument("--force-agent", action="store_true", help="always run an agent turn (even if the parent already matches), e.g. with --note")
    ap.add_argument("--note", default="", help="extra instruction appended to the agent prompt for this run")
    ap.add_argument("--recheck-frozen", action="store_true", help="include frozen modules (e.g. after adding corpus groups): rescore the frozen model on the new train set, then holdout; re-freeze or promote failures")
    ap.add_argument("--plan", action="store_true", help="print the configuration, corpus and donor plan per module and exit (no cluster)")
    a = ap.parse_args()
    man = manifest()
    mods = a.modules or [k for k, v in man.items() if v["role"] == "loop"]
    if a.plan:
        print(f"config={CONFIG or 'medium (legacy layout)'} manifest={CFG['manifest']} specs={CFG['specs']} corpus={CFG['corpus']} prefix={PREFIX} loops={LOOPS_DIR} donor={DONOR or '-'}")
        tr = benches("train", a.no_ckpt, a.train_groups); ho = benches("holdout", a.no_ckpt, a.holdout_groups) if a.holdout_groups != [] else []
        print(f"train {len(tr)} benches, holdout {len(ho)}; {len(mods)} modules")
        for mid in mods + [k for k, v in man.items() if v["role"] in ("parent", "harness") and k not in mods]:
            m = man[mid]; d = donor_for(mid, m) if DONOR else None
            print(f"  {mid:50} {m['module']:30} {m['role']:7} donor={d['id'] if d else '-':45} overlap={d['overlap'] if d else 0:.2f}" + (f"  diff: {port_diff_text(d['spec'], d['my_spec']).splitlines()[0]}" if d else ""))
        return 0
    train = benches("train", a.no_ckpt, a.train_groups)
    holdout = benches("holdout", a.no_ckpt, a.holdout_groups) if a.holdout_groups != [] else []
    import boto3; s3 = boto3.client("s3", region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    ray.init(address=os.environ.get("RAY_ADDRESS", "auto"), log_to_driver=False, runtime_env=RUNTIME_ENV)
    tree_ref = ray.put(tree_tarball())
    prompt_tpl = (HERE / "loop/prompts/module_turn.md").read_text()
    LOOPS_DIR.mkdir(parents=True, exist_ok=True)
    metrics = MetricsLogger.from_config({"backend": "tensorboard", "log_dir": str(LOOPS_DIR / "metrics")})
    start_collector(log_dir=str(LOOPS_DIR / "profile"))      # chia profiler: every ChiaFunction call (prepare/eval/LLM) gets dispatch/complete events
    logf = open(LOOPS_DIR / "manager.log", "a")
    def log(msg):
        line = f"{datetime.now().strftime('%H:%M:%S')} {msg}"; print(line, flush=True); logf.write(line + "\n"); logf.flush()
    llm_lock = threading.Semaphore(a.max_llm)
    def frac(mid):
        r = LoopDB(LOOPS_DIR / mid / "loop.db").best(1)
        return (r[0]["matched_cycles"] / max(1, r[0]["cycles_total"])) if r else -1.0
    done_this_run: set = set()
    def is_frozen(mid):
        if a.recheck_frozen or a.force_agent: return mid in done_this_run   # one pass per module in recheck / forced mode
        return LoopDB(LOOPS_DIR / mid / "loop.db").frozen() is not None
    turns = 0; inflight = {}
    with ThreadPoolExecutor(max_workers=len(mods)) as ex:
        while turns < a.max_turns:
            live = [m for m in mods if not is_frozen(m)]
            if not live and not inflight: break
            for mid in sorted([m for m in live if m not in inflight], key=frac):
                if llm_lock._value <= 0 and len(inflight) >= a.max_llm: break
                inflight[mid] = ex.submit(run_turn, mid, man, tree_ref, prompt_tpl, s3, train, holdout, llm_lock, log, metrics, a.force_agent, a.note); turns += 1
            done = [m for m, f in inflight.items() if f.done()]
            for m in done:
                try:
                    inflight[m].result()
                    n_train_m = len(train) + len([b for b in load_extra_train(m) if b not in train])   # module's own promoted traces count too
                    if a.recheck_frozen and LoopDB(LOOPS_DIR / m / "loop.db").frozen_for(n_train_m): done_this_run.add(m)
                    if a.force_agent: done_this_run.add(m)
                except Exception as e: log(f"[{m}] turn crashed: {type(e).__name__}: {str(e)[:600]} | {traceback.format_exc()[-600:]}")
                del inflight[m]
            time.sleep(10)
        for f in inflight.values():
            try: f.result()
            except Exception: log(f"turn crashed: {traceback.format_exc()[-800:]}")
    metrics.close()
    log(f"manager done after {turns} turns")
    return 0

if __name__ == "__main__":
    sys.exit(main())
