# Benchmarks

The 136 bare-metal RISC-V programs the boomcpp simulators were built and evaluated on: 98 training programs (the
loops' golden traces) and 38 holdout programs (checks the agents never see). Licenses differ per suite; see
[LICENSE.md](LICENSE.md). This directory is not covered by the repository's top-level license.

| Path | Contents |
|---|---|
| `bin/<name>.riscv` | the programs used for the paper's numbers (Chipyard bare-metal ELFs, HTIF console), with debug information stripped; the loaded bytes are unchanged |
| `manifest.json` | per program: suite, train/holdout split, image sha256, RTL cycle counts on MegaBOOM and MediumBOOM, license |
| `src/` | sources and build recipes, one directory per suite |
| `build.py` | rebuilds every program from `src/` into `build/` and compares the result with `bin/` |

| Suite | Programs | Split | Sources |
|---|---|---|---|
| classic microbenchmarks | 36 | train | `src/ubench/<name>/bench.c` |
| generated microbenchmarks `G_*` | 50 | train | `src/generated_bench/microbench/` |
| TACLeBench / LLVM test-suite / BEEBS ports `tb_* lv_* bb_*` | 22 | 12 train, 10 holdout | `src/val_port/variants/` |
| Embench `em_*` | 19 | holdout | `src/holdout/microbench/` |
| CoreMark-PRO ports `cmp_*` | 8 | holdout | `src/cmp_port/`, `src/coremark-pro/` |
| MiBench `mb_susan` | 1 | holdout | `src/mibench_port/variants/susan/` |

Every program runs from reset to its exit and prints its result over HTIF. A region of interest (ROI) is marked
with `roi_begin()` / `roi_end()` (`src/ubench/common.h`), which print the ROI's cycle and instruction counts; the
boomcpp golden traces and the RTL cycle counts in `manifest.json` cover the whole run, from reset to exit.

## Running a program

On a boomcpp simulator (see the top-level README):

    simulators/megaboom/build/run_soc --elf benchmarks/bin/CF1.riscv --max-cycles 1000000

On the Chipyard RTL simulator built from `CkptMegaBoomV3HumanCommitLogTMAConfig` (or the Medium config):

    ./simulator-chipyard.harness-CkptMegaBoomV3HumanCommitLogTMAConfig +permissive +loadmem=benchmarks/bin/CF1.riscv +permissive-off benchmarks/bin/CF1.riscv

The Chipyard harness reports cycles of its 2x clock; `manifest.json` lists core-clock cycles (half of that).

## Rebuilding

Needs the cross toolchain Chipyard installs (`riscv-tools`, `riscv64-unknown-elf-gcc` 13.2.0), GNU make and python3:

    RISCV_BIN=$CHIPYARD/.conda-env/riscv-tools/bin python3 benchmarks/build.py           # all suites
    RISCV_BIN=... python3 benchmarks/build.py seed generated                               # some suites
    python3 benchmarks/build.py --verify-only                                              # compare build/ with bin/

A rebuild reproduces `bin/`: the loaded bytes of all 136 images are identical (the files differ only in symbol-table
noise and in the debug information a rebuild keeps). The runtime exists in two versions, because the programs were built at two times: `roi_verilator.c` for
most suites and `roi_verilator_tma.c` for the 22 ports, whose `roi_end()` also prints the core's top-down counters.
Both versions leave the measured region alone, but the second runs longer after it, so each program must be built
with the version it was built with for its whole-run cycle count to match `manifest.json`.

The recipes also produce gem5 images (`*.gem5.elf`); the pinned-layout runtime keeps benchmark code and data at the
same addresses in both (`src/ubench/README_PINNED.md`). Only the Chipyard images are used here.
