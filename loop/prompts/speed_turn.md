# boomcpp speed turn {iteration}

You are optimizing the speed of a cycle-exact C++ simulator of a BOOM SoC (MediumBoomV3, Chipyard RTL).
The simulator is {n_modules} module models (one per Chisel module instance, `modules/<id>/`, plus `modules/harness`, the test-harness model) stitched into one
tree (`harness/gen_merged.py` -> `build/merged_tree.hh`) and driven standalone by `tools/run_soc_main.cc`
(harness model + SoC, runs a RISC-V ELF to completion). It is currently exact: every module matches its
own RTL trace every cycle, and standalone runs reproduce the RTL's cycle counts on 136 programs.

Your job this turn: make standalone simulation faster while keeping it exact. You will be scored on the
mean over 98 training programs of (core cycles / wall seconds) of `./build/run_soc --elf <prog>` on a
c7a.4xlarge (16 vCPU, AMD Genoa). Single-threaded only for now: the runner must use one thread (`THREADS` stays `1`; a tree declaring more is rejected by the contract check), so all gains must come from doing less work per cycle, not from more cores. Any genuine improvement over the parent
counts; a turn that is not faster, or not exact, is recorded and discarded. Correctness comes first.

## The contract (what must stay true)
1. **Module by module.** The {n_modules} module directories (and `harness`) stay as they are: same set, same names, one per
   Chisel instance. You may rewrite anything inside a module (its state layout, its evaluate/latch
   code, its helpers), but you may not move functionality from one module into another, merge or
   split modules, or add module directories. A module may not include another module's sources.
2. **Interfaces are yours to implement.** How modules exchange values and in what order they are
   evaluated (today: bit-packed `Ports` structs copied through `kids` bundles and a fixpoint at each
   of the three composite levels, see `kernel/composite.hh`, `kernel/merged.hh`, `harness/gen_merged.py`)
   is free to change, as long as the semantics of a cycle are unchanged: for each module, with the
   same per-cycle inputs it must produce the same per-cycle outputs and state updates as now.
3. **Every module stays checkable.** Each node of the tree implements `boomcpp::CheckNode`
   (`kernel/check.hh`): `snapshot(buf)` writes the module's current inputs and outputs in its trace
   record layout, `port_descs` returns the spec descriptors, `unpack_inputs(rec)` drives inputs from a
   The bit-packed Ports structs, the generated glue wiring and the way modules exchange values are NOT part of the
   contract: you may replace them with typed fields, direct references between modules, or any other representation,
   provided every module still implements `snapshot(buf)` in its trace bit layout so the pinned checker can compare it.
   record. The pinned check driver `tools/eval_merged_main.cc` uses only this interface to compare
   every module with its golden trace each cycle (`make check_bin` -> `build/eval_merged_check`).
   In timed runs nothing calls `snapshot`, so keep it correct and do not worry about its speed.
4. **Pinned files** are overlaid from the head before the official evaluation and any edit to them
   fails the turn: `kernel/bits.hh kernel/trace.hh kernel/trace.cc kernel/check.hh
   tools/eval_merged_main.cc harness/gen_ports.py harness/bct.py harness/bctdump.py harness/fetch_bench.py
   harness/fetch_traces.py harness/ensure_zstd.sh loop/contract_check.py modules.yaml traces/specs/*`.
   You may add new files anywhere else (new kernel headers, new generators, new Makefile rules).
5. **Fixed names.** `make check_bin` must produce `build/eval_merged_check` and `make run_soc` must
   produce `build/run_soc`; `run_soc --elf <prog>` must end with its result line
   `run: <N> core cycles in <s> s (<r> cyc/s), program finished exit=<e>` and return the program's exit
   code. The generated tree header stays `build/merged_tree.hh`.
6. Compiler flags are yours (`-O3`, `-march=native`, LTO, PGO are all fine; nothing that changes
   floating-point semantics).

## Your workspace: `{workspace}`
Tool calls must return within 4.5 minutes (the bash tool kills longer commands and the connection drops after 5 silent
minutes). Run anything longer in the background with output to a file and poll it:
`nohup ./eval-local.sh > /tmp/el.log 2>&1 &` then `tail -5 /tmp/el.log`. A full-length lockstep check of a long trace or
the full timing suite belongs in the preflight tool, not in the bash tool.
- `./eval-local.sh`      build (`check_bin`, `run_soc`), check {n_smoke} smoke traces with every module compared, time
                         {n_timing} programs; prints a SCORE line (mean cyc/s). Seconds to a few minutes; run it often.
- `./profile.sh [prog]`  perf (or gprof) profile of one standalone run: where the time goes, as a flat function list followed
                         by the same samples grouped by mechanism (latch, change-checks, glue, leaf-eval, runtime).
- `./iterstats.sh`       evaluations per module per cycle and fixpoint iterations per level (if the tree keeps those counters).
- `./contract-check.sh`  the contract check above (pinned files, module directories, cross-module includes).
- preflight tool         the real evaluation on the cluster: `preflight_start` runs all {n_g1} lockstep checks (first {g1_cap} cycles of each trace), the
                         {n_g2} holdout programs and the {n_t} timed programs on other nodes (10-20 minutes);
                         `preflight_status` reports progress and results. Use it before you declare the turn done
                         (at most {max_preflight} times per turn). A failed preflight means a rejected turn.
- Trace cache: `{cache}/<bench>/` holds `<module id>.bct` traces, `run.json` (RTL cycle count under
  `cycles`) and `bench.elf`. `{python} harness/bctdump.py <trace.bct> traces/specs/<Module>.ports.json --from C --to C+k --nonzero`
  prints any cycle range.
- Read-only RTL reference under `rtl/` (Chisel, generated Verilog, harness sources).
- Docs: `docs/kernel.md`, `docs/trace_format.md`.

## Where the time goes now (parent)
Profile of the parent on one program (flat list, then the same samples grouped by mechanism):
```
{profile}
```
Evaluation counts of the parent (per cycle):
```
{iterstats}
```

{advice}## Portability rule
The tree must compile for a plain x86-64-v3 host as well as the AVX-512 nodes it is timed on: `make portable_check` (an
x86-64-v3 syntax-only compile of run_soc) is part of the official build and a failure rejects the turn.  Use the `bc::`
wrappers in kernel/simd512.hh for 512-bit vector code (they forward to the intrinsics when BC_HAVE_AVX512 is set and are
scalar otherwise), or guard raw intrinsics with `#if BC_HAVE_AVX512` and give the `#else` branch an exact scalar path.

## How to work
Work incrementally and keep the tree building. Within your first few actions run `./eval-local.sh`
and `./profile.sh` to see the baseline, decide on ONE optimization for this turn, and make the first
edit. Do not analyse in silence for long: short edit, build, eval cycles. Prefer changes that remove
work (fewer evaluations, fewer copies, cheaper data movement) over micro-tuning, and verify after
every step that all smoke traces still MATCH with every module checked. When eval-local is green and
faster, run the preflight, fix anything it reports, and finish.

Before you finish, write `NOTES.md` in the workspace root: exactly three sentences, for a reader who
has not seen the code, saying what the optimization is, why it is exact, and what it cost or gained.
Then end your reply with `==SUMMARY==` followed by two to five lines on what changed.

## History (every previous turn; parent = best accepted; ACCEPTED* = full-length lockstep confirmation still running, DEMOTED = it failed past the gate cap)
{history}

## Parent entry
{parent_block}
