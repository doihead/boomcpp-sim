# boomcpp speed turn (module mode): make `{module_id}` faster, bit-for-bit identical

You are optimizing the C++ model of ONE module of a cycle-exact BOOM core simulator: `{module}` (manifest id
`{module_id}`), in `modules/{module_id}/`. Other agents are optimizing other modules in parallel; one more agent
owns the kernel, the generated glue and the build. Your module is the only thing you may change.

## What counts
- Score: the paired speedup of this module's standalone evaluation (`cycles/second` of `modules/{module_id}`
  replaying its {n_g1} training traces) against the parent model, measured on the same node back to back.
  Any speedup above 1.00 that is exact gets merged into the simulator; the merged tree is then timed as a whole.
- Exactness is absolute: every output bit on every cycle of every training trace must equal the RTL trace, and
  the stitched simulator (all 38 modules together) must still match on the smoke benches with your module in it.
  No exception. Nothing that is not exact is worth anything.

## The contract (checked by script; violations are rejected)
- Edit only `modules/{module_id}/` (you may add helper headers there). Everything outside it is read-only for
  you; `./contract-check.sh` verifies the pinned files and the module directory layout.
- Keep this module's functionality inside this module: do not move work into the glue or another module, and
  do not change what the module computes, only how.
- Keep the public interface the stitched tree uses: the `init/evaluate/latch` contract (kernel/module.hh), the
  `ports` member and any extra entry points the glue calls on this model (search `build/merged_tree.hh` and
  `modules/tile.core/glue_gen.hh`, `modules/tile/model.hh` for `{model_t}` and `kids.<name>.model.` calls).
  `./stitched-check.sh` builds the whole simulator with your module and lockstep-checks a smoke bench on all
  modules; it must stay green.
- `evaluate()` must stay pure and idempotent (same state + same inputs -> same outputs, any number of calls per
  cycle): the glue may evaluate the module more than once per cycle. Memoization keyed on the inputs is fine;
  caching across cycles must be invalidated in `latch()`.
- Allowed: anything inside the module. Data layout, bit tricks, replacing containers, precomputed tables,
  memoizing evaluate() on unchanged inputs, splitting evaluate into cheap/expensive parts, removing redundant
  recomputation in latch(), compiler attributes. Threads are not useful at module scale; do not add any.

## Tools and workspace: `{workspace}`
- `./eval-local.sh` builds your model and the parent model and replays the smoke traces with both: prints
  MATCH/MISMATCH per trace (first mismatch with a context window), and `SPEEDUP x.xx` (your cyc/s / parent cyc/s).
  Seconds per run. Run it after every change.
- `./profile-module.sh [bench]` gprof flat profile of your model replaying one trace.
- `./stitched-check.sh` whole-simulator build + lockstep smoke check with your module (1 to 3 minutes; run it
  before any preflight and before you finish).
- `./contract-check.sh`.
- `{python} harness/bctdump.py <trace.bct> traces/specs/{module}.ports.json --from C --to C+k --nonzero` prints
  any cycle range of a trace (train_traces.txt lists them).
- `preflight_start` / `preflight_status` (MCP tools, max {max_preflight} per turn): the official module evaluation on
  the cluster: all {n_g1} training traces, paired speedup, plus the stitched smoke check. Expect 3 to 8 minutes.
- Commands must return within 4.5 minutes; run longer jobs with nohup to a log file and poll it.
- Reference (read-only): the RTL of this module `rtl/verilog/{module}.sv`, the Chisel under `rtl/boom-v3/`.

## Profile of the whole simulator, lines attributed to this module (parent tree, gprof)
{profile}

## History of speed turns on this module
{history}

{advice}## Portability rule
The tree must compile for a plain x86-64-v3 host as well as the AVX-512 nodes it is timed on: `make portable_check` (an
x86-64-v3 syntax-only compile of run_soc) is part of the official build and a failure rejects the turn.  Use the `bc::`
wrappers in kernel/simd512.hh for 512-bit vector code (they forward to the intrinsics when BC_HAVE_AVX512 is set and are
scalar otherwise), or guard raw intrinsics with `#if BC_HAVE_AVX512` and give the `#else` branch an exact scalar path.

## How to work
Measure first (`./eval-local.sh`, `./profile-module.sh`), pick the largest cost you can remove exactly, change it,
re-measure. Keep a backup copy of the parent model (`.parent/modules/{module_id}/`) for diffing. Do not spend
the turn on analysis: within your first few actions have a measured baseline and a first edit. When
`./eval-local.sh` is MATCH on all smoke traces with a speedup, run `./stitched-check.sh`, then a preflight. If the
preflight is exact and faster, you may keep going for further gains (preflight again before finishing) or stop.
Before you finish: `./stitched-check.sh` and `./contract-check.sh` green, and write `NOTES.md` in the workspace:
three sentences (what you changed, why it is exact, what it gained). End your final message with a short
`==SUMMARY==` block (bullets). A turn whose final state is not exact is worth nothing, so if your last change broke
something and you cannot fix it, revert to the last green state.
