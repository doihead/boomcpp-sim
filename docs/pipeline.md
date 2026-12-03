# Golden-trace pipeline

The loops score module models against **golden traces**: per-cycle port values of each BOOM module instance,
recorded from a Verilator simulation of the RTL on every benchmark program. Each module's trace file is
`<module id>.bct` ([trace_format.md](trace_format.md)). The traces are tens of GB per configuration and are not
shipped, except for two programs in `traces/sample/`. `pipeline/run_pipeline.py` regenerates them from the pinned RTL. You need them to rerun the loops, or to
lockstep-check a simulator module by module. You do not need them to build or run the shipped simulators.

## The RTL

`configs/chipyard_pin.json` pins the RTL: branch `chia-fast-sim-artifact` of
[ucb-bar/chipyard](https://github.com/ucb-bar/chipyard), with the branches of the same name of
[riscv-boom/riscv-boom](https://github.com/riscv-boom/riscv-boom) and
[ucb-bar/testchipip](https://github.com/ucb-bar/testchipip) as submodules. That Chipyard branch defines the two
configurations the simulators model, `MegaBoomV3HumanCommitLogTMAConfig` and `MediumBoomV3HumanCommitLogTMAConfig`.
It also defines their `Ckpt*` variants, which the traces are recorded on (UART divisor, 64 GiB memory map, commit
trace port). The testchipip branch maps SimDRAM's memory with `MAP_NORESERVE`, so the 64 GiB map fits on ordinary
hosts.

```bash
git clone -b chia-fast-sim-artifact https://github.com/ucb-bar/chipyard && cd chipyard && ./build-setup.sh
python -m pipeline.chipyard_state check configs/chipyard_pin.json <chipyard>    # "matches the pin"
python -m pipeline.chipyard_state apply configs/chipyard_pin.json <chipyard>    # move a checkout to the pin
```

On a cluster, the `rtl` stage applies the pin to the Chipyard node's checkout itself. The published traces were built with Verilator 5.022
(Chipyard's conda environment) and `riscv64-unknown-elf-gcc` 13.2.0 for the programs.

## Running it

```bash
ray job submit --address $RAY_DASHBOARD --no-wait --working-dir . \
  --runtime-env-json '{"excludes": ["chipyard", "build", "loops", "snapshots", "traces/*.bct", "traces/sample", "**/__pycache__", "configs/*/rtl", "configs/*/traces", "simulators/*/build", "benchmarks/build", "benchmarks/src"],
                       "env_vars": {"RAY_ADDRESS": "'$RAY_ADDRESS'", "BOOMCPP_HOME": "'$PWD'", "BOOMCPP_TRACE_BUCKET": "'$BOOMCPP_TRACE_BUCKET'"}}' \
  -- python -m pipeline.run_pipeline --config MegaBoomV3HumanCommitLogTMAConfig --name mega
```

For MediumBOOM, use `--config MediumBoomV3HumanCommitLogTMAConfig --name medium`. The stages are:

| Stage | Where | What |
|---|---|---|
| `rtl` | `chipyard` node | apply the pin; add the `Ckpt*` variant if missing; elaborate; walk the instance hierarchy; derive the module manifest from `pipeline/rules_boom.yaml`; extract port specs; inject trace taps; build the trace simulator. It writes `configs/<name>/{modules.yaml,specs/,hierarchy.json,rtl/,sim/,rtl.json}` and puts the simulator in `s3://<bucket>/boomcpp-traces/v2/<name>/_rtl/`. Under an hour on a `c5.9xlarge`. |
| `traces` | `verilator_run` nodes | one task per program in `traces/corpus_v1.json`; each runs the trace simulator from reset to exit and uploads `<bench>/{run.json,bench.elf,<module>.bct}` to `s3://<bucket>/boomcpp-traces/v2/<name>/`. Each run is capped by `sim.timeout_s` in `pipeline/corpus_v1.yaml` (3 hours). |
| `bundle` | head | `configs/<name>/corpus.json` and `bundle.json`, with the hashes of everything above |

A stage is skipped when its outputs exist, so an interrupted run resumes; `--force-rtl` / `--force-traces` redo one.
`--stages rtl` runs only that stage. `--benches CF1 EM1` restricts the traces to some programs. To run the `rtl`
stage against a local checkout instead of a cluster node, use `--local-rtl <chipyard>` (`pipeline/build_rtl_local.py`
does the same without Ray).

## Checking a rerun against the published RTL

The repository holds the stage outputs the shipped simulators were built against: `configs/<name>/modules.yaml`,
`specs/` and `hierarchy.json`, plus `published.json` with their hashes. A rerun overwrites the first three in place,
so `git diff configs/` shows any difference. The manifest and specs should come out identical; `hierarchy.json`
differs only in its `gen_dir` line, which records your checkout's path. (Checked on a fresh machine with the
`chia-chisel-build` image: both configurations reproduce the shipped manifest and specs, and the generated Verilog
matches the Verilog the published traces came from except for Scala source-line numbers in comments.) `--compare-manifest`
and `--compare-specs` compare against another copy, for example when you rerun under a new `--name`.

The pipeline uses the same programs for every configuration, so the traces of a configuration cover all 136 programs
in `benchmarks/bin`. Their whole-run cycle counts should equal `rtl_cycles` in `benchmarks/manifest.json`. A program
whose count differs points at a different RTL, Verilator or program image.

## Checkpoint windows

The original corpus also traced 10M-instruction windows of SPEC CPU2017 Linux checkpoints (corpus group `ckpt`).
SPEC is licensed, so this release has no checkpoints, and the `ckpt` groups in the corpus files are empty. The code
paths remain: `BOOMCPP_CKPT_BUCKET` names an S3 bucket of your own checkpoint ELFs, and `pipeline/corpus_v1.yaml`
describes the window.
