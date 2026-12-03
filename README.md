# CHIA fast simulators: cycle-exact C++ models of BOOM

This repository holds the C++ simulators of the BOOM out-of-order RISC-V core described in section 5.1 of the CHIA
paper, together with everything needed to rebuild, check and regenerate them. LLM agents wrote the simulator code,
running in CHIA loops. Each module of the RTL got its own loop, scored cycle by cycle against golden traces of the
Verilator simulation; a final loop then made the stitched simulator faster while every module stayed exact.

| Simulator | Models | Speed (paper, Figure 4) | vs Verilator 1 thread |
|---|---|---|---|
| `simulators/megaboom` | `MegaBoomV3HumanCommitLogTMAConfig` | 206.9K cycles/s | 115x |
| `simulators/mediumboom` | `MediumBoomV3HumanCommitLogTMAConfig` | 289.8K cycles/s | 96x |

Speeds are means over the 136 programs of `benchmarks/` on an AMD Zen 4 host (`eval/speed_sweep/`).

Both are cycle-exact against the RTL: every module matches its RTL trace cycle by cycle, and each of the 136
benchmark programs runs to exit in exactly the RTL's cycle count. They also produce the core's 110 top-down (TMA) performance counters and its HPM CSRs.

## Quick start

Needs Linux on x86-64, GNU make, `g++` 12 or newer (C++20), python3 with PyYAML, and the zstd library with headers
(`apt install build-essential python3-yaml libzstd-dev`).

```bash
cd simulators/megaboom
make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check
./build/run_soc --elf ../../benchmarks/bin/CF1.riscv --max-cycles 1000000
./build/run_soc --elf ../../benchmarks/bin/CF1.riscv --max-cycles 1000000 --dump-counters   # + TMA counters, HPM CSRs
```

The build uses `-march=native`. Hosts with AVX-512 (e.g. AMD Zen 4) take the fast paths. Any x86-64-v3 host builds the
same bit-exact model through the scalar fallbacks, which `portable_check` enforces. Without a system zstd,
`ZSTD_DIR=$(bash harness/ensure_zstd.sh | tail -1)` builds a local copy.

`run_soc` runs bare-metal Chipyard programs (HTIF console, `-specs=htif_nano.specs`) from reset to exit and prints
`run: N core cycles in T s (S cyc/s), program finished exit=0`. Its cycle counts are core-clock cycles; the Chipyard
harness reports twice that. To check all 136 programs against their RTL cycle counts:

```bash
python3 eval/speed_sweep/run_sweep.py --sim boomcpp --bin simulators/megaboom/build/run_soc --config megaboom --out /tmp/mega.jsonl
```

To compare every module with the RTL cycle by cycle, use the sample golden traces in `traces/sample/` (CF1 and EM1, for
both configurations):

```bash
cd simulators/megaboom && make -j16 PY=python3 ZSTD_DIR=system check_bin
./build/eval_merged_check --bench-dir ../../traces/sample/megaboom/CF1 --check-all     # MATCH matched=37688/37688
```

The shared runtime at the top level has a self-test, which also needs the Python `zstandard` module
(`apt install python3-zstandard`): `make PY=python3 test`.

## Layout

| Path | What |
|---|---|
| `simulators/megaboom`, `simulators/mediumboom` | the two simulators: standalone source trees, each with its own Makefile (`EXPORT.md` records where it came from) |
| `benchmarks/` | the 136 programs (images, sources, build recipes, RTL cycle counts); each suite keeps its own license ([benchmarks/LICENSE.md](benchmarks/LICENSE.md)) |
| `eval/speed_sweep/` | how the speeds were measured, and the data behind Figure 4 |
| `kernel/`, `harness/`, `tools/`, `tests/`, `Makefile` | the shared runtime the loops start from: module contract, trace format, port-header generators, evaluators |
| `docs/` | [kernel.md](docs/kernel.md) (module contract), [trace_format.md](docs/trace_format.md) (golden traces), [pipeline.md](docs/pipeline.md), [loops.md](docs/loops.md), [cluster.md](docs/cluster.md) |
| `pipeline/` | golden-trace pipeline: pinned RTL, module manifest from rules, port specs, tapped Verilator build, traces |
| `configs/` | per-configuration manifests, port specs and corpora (`mega`, `medium`, `medium_v2`); `chipyard_pin.json` pins the RTL |
| `loop/` | the module loops, the speed loop, prompts, and their submit script |
| `traces/sample/` | golden traces of two programs per configuration, for the lockstep check |
| `cluster/` | a CHIA cluster template for the pipeline and the loops |

The `simulators/*` trees build on their own. The rest of the repository is what produced them.

## The RTL

The simulators model the RTL on the `chia-fast-sim-artifact` branches of
[ucb-bar/chipyard](https://github.com/ucb-bar/chipyard/tree/chia-fast-sim-artifact),
[riscv-boom/riscv-boom](https://github.com/riscv-boom/riscv-boom/tree/chia-fast-sim-artifact) and
[ucb-bar/testchipip](https://github.com/ucb-bar/testchipip/tree/chia-fast-sim-artifact), with commits pinned in
`configs/chipyard_pin.json`. Their cycle counts equal those of the `Ckpt*` variants of the two configurations,
Verilated with zero-initialized state (`eval/speed_sweep/verilate.sh`).

## Regenerating

Rerunning the loops needs a CHIA cluster with LLM access and golden traces generated from the RTL; see
[docs/pipeline.md](docs/pipeline.md), [docs/loops.md](docs/loops.md) and [docs/cluster.md](docs/cluster.md). The paper's corpus of benchmarks also included
SPEC CPU2017 checkpoint windows, which are licensed and not distributed here. A rerun therefore trains and checks on the
136 bare-metal programs only.

## License

BSD 3-Clause ([LICENSE](LICENSE)), except `benchmarks/`, whose programs keep their own licenses
([benchmarks/LICENSE.md](benchmarks/LICENSE.md)). Third-party notices are in [NOTICE](NOTICE).
