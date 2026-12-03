#!/usr/bin/env python3
"""Submit a boomcpp loop to a running Ray cluster (see docs/cluster.md for bringing one up).

    python3 loop/submit.py modules mega [manager args]            # per-module loops for configuration `mega`
    python3 loop/submit.py convert mega medium [manager args]     # module loops seeded from another config's models
    python3 loop/submit.py speed mega [speed-manager args]        # the speed loop on configuration `mega`

Required environment:
  RAY_ADDRESS            <head>:<gcs port>, as the job sees it
  RAY_DASHBOARD          http://<head>:<dashboard port>, where `ray job submit` reaches the cluster
  BOOMCPP_CHIPYARD       Chipyard checkout on the head (branch chia-fast-sim-artifact of ucb-bar/chipyard)
  BOOMCPP_TRACE_BUCKET   S3 bucket holding the golden traces (harness/gen_traces.py, pipeline/run_pipeline.py)

Every other BOOMCPP_* variable set in your environment is passed through to the job (e.g. BOOMCPP_MAX_LLM,
BOOMCPP_MODEL / BOOMCPP_EFFORT for module turns, BOOMCPP_SPEED_MODEL / BOOMCPP_SPEED_EFFORT for speed turns,
BOOMCPP_TREE_OVERLAY, BOOMCPP_TRACE_PREFIX, BOOMCPP_CKPT_BUCKET).  Loop databases go to loops/<config>/, speed-loop
snapshots to snapshots/speed_<config>/.  The job id is printed and written next to the database.
"""
from __future__ import annotations
import json, os, re, subprocess, sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
REQUIRED = ("RAY_ADDRESS", "RAY_DASHBOARD", "BOOMCPP_CHIPYARD", "BOOMCPP_TRACE_BUCKET")
EXCLUDES = ["chipyard", "build", "loops", "snapshots", "traces/*.bct", "traces/v*", "traces/sample", "**/__pycache__", "configs/*/rtl",
            "configs/*/traces", "simulators/*/build", "benchmarks/build", "benchmarks/src"]


def main() -> None:
    if len(sys.argv) < 3 or sys.argv[1] not in ("modules", "convert", "speed"):
        sys.exit(__doc__)
    kind, config, rest = sys.argv[1], sys.argv[2], sys.argv[3:]
    donor = None
    if kind == "convert":
        if not rest: sys.exit("convert needs a donor configuration: loop/submit.py convert <config> <donor> [args]")
        donor, rest = rest[0], rest[1:]
    missing = [v for v in REQUIRED if not os.environ.get(v)]
    if missing: sys.exit(f"set {' '.join(missing)} (see the docstring: python3 {sys.argv[0]})")
    if not (REPO / "configs" / config / "modules.yaml").exists():
        sys.exit(f"configs/{config}/modules.yaml not found: run the pipeline for this configuration first (docs/pipeline.md)")

    env = {k: v for k, v in os.environ.items() if k.startswith("BOOMCPP_")}
    env.update(RAY_ADDRESS=os.environ["RAY_ADDRESS"], BOOMCPP_CONFIG=config, BOOMCPP_CONFIGS_DIR=str(REPO / "configs"),
               BOOMCPP_LOOPS_DIR=str(REPO / "loops" / config))
    if donor: env["BOOMCPP_DONOR"] = donor
    if kind == "speed":
        env.setdefault("BOOMCPP_SNAPSHOT_DIR", str(REPO / "snapshots" / f"speed_{config}"))
        env.setdefault("BOOMCPP_MAX_LLM", "1")                       # one whole-tree agent; module turns take more
        env.setdefault("CLAUDE_CODE_MCP_TOOL_IDLE_TIMEOUT", "600000")   # preflight builds can be silent for minutes
    module = "loop.speed_manager" if kind == "speed" else "loop.manager"
    runtime_env = {"excludes": EXCLUDES, "env_vars": env}
    cmd = ["ray", "job", "submit", "--address", os.environ["RAY_DASHBOARD"], "--no-wait", "--working-dir", str(REPO),
           "--runtime-env-json", json.dumps(runtime_env), "--", "python", "-m", module, *rest]
    if os.environ.get("DRY_RUN"):
        print(json.dumps(runtime_env, indent=1)); print(" ".join(cmd[:8]), "...", " ".join(cmd[-3 - len(rest):])); return
    out = subprocess.run(cmd, capture_output=True, text=True, cwd=REPO)
    m = re.search(r"raysubmit_[A-Za-z0-9]+", out.stdout + out.stderr)
    if not m: sys.exit(f"submission failed:\n{out.stdout}{out.stderr}")
    (REPO / "loops" / config).mkdir(parents=True, exist_ok=True)
    (REPO / "loops" / config / f"{'speed' if kind == 'speed' else 'manager'}_job.txt").write_text(m.group(0) + "\n")
    print(m.group(0))


if __name__ == "__main__":
    main()
