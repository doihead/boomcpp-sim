# tile.frontend.rtlbpd: the branch predictor banks from RTL

`fe::RtlBPD` (`rtlbpd.hh`) is a drop-in replacement for `fe::BPD`, the frontend's `BranchPredictor`. It keeps the
predictor's glue logic in C++ and runs the two `ComposedBranchPredictorBank` instances as Verilator models of one bank
implementation's RTL. The glue covers request and update steering across the two banks, the registered per-bank
history, the `io_f3_fire` gating and the response selection. It is selected at compile time with `-DBOOMCPP_RTLBPD`;
each implementation is built into its own binary.

## Implementations

| `RTLBPD_IMPL` | RTL | bank |
|---|---|---|
| `tage` (default) | `MegaBoomV3Config` | TAGE-L: uBTB, BIM, BTB, 6-table TAGE, loop. The 18 SRAM macros it uses are taken from the top's `mems.v`. |
| `swbpd` | `SwBPDMegaBoomV3Config` | `SwBranchPredictorBank`. Its lanes are DPI harnesses that call the C predictor in `btb_sw.cc` and `predictor_sw.cc`; `globalHistoryLength` is 32. |

```
vsrc/<impl>/filelist.f   one implementation: its sources, listed relative to filelist.f (verilator -F)
rtlbpd.hh                fe::RtlBPD
rtlbpd_vl.hh             the Verilator headers (included at global scope by tools/run_soc_main.cc)
```

To add an implementation, create `vsrc/<name>/` with its sources and a `filelist.f`. The RTL's top module must be
`ComposedBranchPredictorBank` with the frontend's geometry: 2 banks of 4 lanes and 40-bit addresses.

- **C/C++ files** listed in `filelist.f` (the C side of DPI imports) are compiled and linked with the bank.
- **Ports may be missing.** firtool drops unused inputs and constant outputs. For example, the SwBPD bank has no f1
  responses, no meta, and no `io_f0_mask`, `io_f3_fire` or `io_update_bits_cfi_mispredicted`. An absent input is not
  driven, and an absent output reads as 0, which is what the outputs dropped from both banks in `vsrc/` are. An
  implementation that drops an output with a nonzero constant needs that constant added in `rtlbpd.hh`.
- **The history length follows the bank.** The frontend is built with `globalHistoryLength` set to the bank's
  `io_f1_ghist` width.
- **Meta width:** at most 128 bits, the frontend's `U128` meta store.
- **Shared DPI state and edge order.** The two banks are separate models, and bank 1's clock edge runs before bank 0's.
  If the DPI C code keeps process-global state that both banks touch, the order of calls within an edge can change
  results. Such code can define `extern "C" void rtlbpd_dpi_edge_end()`, which runs after both banks' edges, and use it
  to defer work. `vsrc/swbpd/dpi_order.cc` uses it to make the shared C BTB see its calls in the order of the full-SoC
  Verilator build: lookups first, then bank 1's update, then bank 0's. Without it, 6 of the 136 corpus programs differ
  from `run_soc_swbpd` by a few cycles.

## Build and run

Verilation and compilation are separate steps.

```
make rtlbpd_verilate RTLBPD_IMPL=swbpd   # verilator --cc into build/rtlbpd/swbpd/ (verilator on PATH, or VERILATOR=...)
make run_soc_rtlbpd  RTLBPD_IMPL=swbpd   # compiles that C++ and the DPI C code, links build/run_soc_rtlbpd_swbpd
build/run_soc_rtlbpd_swbpd --elf prog.riscv ...       (all run_soc options, --checkpoint included)
```

- Each implementation has its own build directory and binary. Switching between implementations that are already
  built needs no rebuild.
- The compile step never runs Verilator. It stops if the implementation has not been verilated, or if `filelist.f` or
  one of its `.v`/`.sv` files is newer than the verilation. Changing a C file only needs the compile step.
- The verilation step also writes `rtlbpd_ports.hh`, listing which ports the bank has and their widths. `rtlbpd.hh`
  checks it against the frontend's configuration at compile time.
- Verilation uses the zero power-on state of `harness/rtl/bct.mk`: `RANDOMIZE_*_INIT`, `RANDOM = 0`,
  `--x-initial 0`, `--x-assign 0`. This is also the state `fe::BPD::init` starts from.

## Checks

- `--rtlbpd-check` steps an `fe::BPD` beside the RTL banks and compares their f1/f2/f3/meta outputs every cycle. It
  prints the first 10 mismatches and a summary. It is compiled in only for banks with the stock bank's ports, and is
  meaningful only for `vsrc/tage`, the bank that `fe::BPD` models. Other banks refuse the option.
- `make rtlbpd_test` (`tests/rtlbpd/tb.cc`) is a random-stimulus lockstep of `RtlBPD` against `fe::BPD`, for `tage` only.
  It also checks that no bank output depends combinationally on a bank input. `RtlBPD` samples the outputs right after
  the posedge, which assumes this.
- `make swbpd_test` (`tests/swbpd`) checks `fe::SwBPD` against a Verilator build of the SwBPD `BranchPredictor`.

Results (Verilator 5.054):
- **`tage` lockstep test:** passes over 5 seeds and 12M cycles, with about 8M TAGE provider hits per 3M cycles.
  Bugs planted in the glue are caught; ungating `io_f3_fire` is not observable, because the stock bank ANDs it with its
  own s3 valid.
- **`tage` system runs:** on the 136-program corpus, cycle counts with and without the check are identical to
  `run_soc` and to the RTL, with 0 check mismatches. On the `ckpt0-notime-noasid` Linux checkpoint over 10M cycles, the
  commit log, console and all counters are identical to `run_soc`.
- **`swbpd` system runs:** on the corpus, cycle counts are identical to `run_soc_swbpd`. On the checkpoint over 10M
  cycles, the commit log, console and all counters are identical to `run_soc_swbpd`. The SoC tests pass.

## Cost

- **`tage`:** about 1.3 µs per bank per cycle, nearly all in the posedge eval, because Verilator computes every flop's
  next state on every edge. Runs are 1.7× slower than `run_soc` on the corpus and 1.8× slower on Linux (145k cycles/s
  with the check, against 259k).
- **`swbpd`:** about the same speed as `run_soc_swbpd`.
