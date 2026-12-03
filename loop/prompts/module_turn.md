# boomcpp module turn — {module_id} ({module})

You are building a cycle-exact C++ model of ONE module of the BOOM core
({rtl_config}, Chipyard RTL). The model is scored against golden traces of the
real RTL: every output bit of every cycle must equal what the RTL produced.
Nothing else matters until that holds; speed is the second objective.

## What you are given
- Module: `{module}` at RTL instance `{instance_path}` (manifest id `{module_id}`).
- Chisel source (read-only): {chisel_files}
- Generated Verilog of exactly this module (read-only; the ground truth for
  bit widths, reset values and the exact logic as elaborated): {verilog_file}
  Parameters: {params_line}.
- Port spec: `{ports_json}` (inputs then outputs; `comb_deps` = outputs that
  depend on inputs in the same cycle; everything else depends on state only).
- Your workspace: `{workspace}`. The model you edit is
  `modules/{module_id}/model.hh`; the generated port struct is
  `build/{module}_ports.hh` (do not edit).
- Traces: `{n_train}` training traces, total `{train_cycles}` cycles.

{composite_block}
## The contract (kernel/module.hh, docs/kernel.md)
```cpp
struct {module}Model : boomcpp::Module<{module}Ports> {{
  void init() override;      // power-on state: ALL zero (the RTL sim runs with --x-initial 0)
  void evaluate() override;  // ports.out = f(state, ports.in). No state writes. Idempotent.
  void latch() override;     // state <- next state. May read ports.in and your evaluate() temporaries.
}};
```
- `reset` is an ordinary input (`ports.in.reset`). Model synchronous reset
  exactly as the Chisel does (RegInit values apply on the posedge where reset
  is high; registers without init keep their value through reset).
- Cycle c of the trace is sampled with all signals settled; your evaluate()
  for cycle c sees the recorded inputs of cycle c and must produce the recorded
  outputs of cycle c; then latch() moves to cycle c+1.
- Control state must be exact. Datapath storage is plain C++ containers.
- Do not invent sub-boundaries that are not in `modules.yaml`.

## Scoring
`matched_cycles_total` = sum over traces of cycles before the first mismatch
(full length if none), then `traces_matched`, then cycles/second.
The comparator stops at the first mismatch and prints the differing output
ports with expected/got, plus a window of inputs and expected outputs around
it. Read that window: it tells you which cycle's inputs your state machine
mishandled.

## How to work
Work incrementally. Within your first few actions, write a compiling model.hh
that declares the obvious state registers (from the Verilog `reg` declarations)
and drives the outputs that depend only on state, then run `./eval-local.sh`.
Do not try to derive the whole module in your head first: long silent analysis
hits the output budget and produces nothing. Each cycle of edit, eval, read the
mismatch window, fix, costs seconds. Add behaviour one output group at a time.
1. `./eval-local.sh` in the workspace builds and runs the model on the
   training traces (first mismatch per trace with a context window, SCORE
   line at the end). It takes seconds; run it often.
2. `{python} harness/bctdump.py <trace.bct> traces/specs/{module}.ports.json --from C --to C+k --nonzero [--ports regex]`
   prints any cycle range of a trace (train_traces.txt lists the traces).
   The port spec is `traces/specs/{module}.ports.json`; the generated C++
   port struct is `build/{module}_ports.hh` (field names = port names).
3. Fix the earliest mismatch first. Most mismatches are: a register updated
   in the wrong priority order (later Chisel `when` wins), a width/truncation
   (check the Verilog), a one-hot vs binary encoding, a reset-value mistake,
   or a same-cycle dependency you modelled as registered (or vice versa).
4. When every training trace matches, say so; the loop then runs the holdout
   traces. A holdout mismatch becomes a new training trace.

## History
{history}

## Parent entry
{parent_block}

Only edit `modules/{module_id}/model.hh` (you may add helper headers next to
it). Do not touch kernel/, harness/, tools/ or the traces.
Finish with a short summary of what you changed and why (two to five lines),
starting with the line `==SUMMARY==`.
