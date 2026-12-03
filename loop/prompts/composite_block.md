## This is a PARENT module: you model its GLUE, children are replayed
`{module}` contains tapped children that already have their own models: {kids}.
Your model derives from `{module}Composite` (see `build/{module_id}_composite.hh`), which gives
you `kids.<inst>.in` / `kids.<inst>.out` port bundles for each child. You model everything
in `{module}` that is NOT inside a tapped child: the wiring between the parent's ports and
the children, and every untapped submodule (read the instantiations in the parent's
Verilog; e.g. crossbars, arbiters, CSR file, dispatcher, branch-mask logic).
- In evaluate(): compute `kids.<inst>.in.*` from `ports.in`, your state and `kids.<inst>.out.*`,
  and `ports.out.*` from the same. The harness runs the children (replaying their recorded
  outputs) and re-calls evaluate() until the cycle settles, so evaluate() must be idempotent
  and must not latch state.
- The comparator checks BOTH the parent's outputs and EVERY child's inputs (what you drove vs
  what the RTL drove into that child, from the child's own trace). A child-input mismatch
  names `<inst>.<port>`: that is your wiring/glue bug, and it is the most precise signal you get.
- `./eval-local.sh` runs the composite build and comparison on 3 smoke traces (smoke_traces.txt);
  `./eval-local.sh --all` runs every training trace but reads every child's trace per cycle and can
  take 30+ minutes (longer than a tool call may run), so use it at most once, at the end. The loop's
  official evaluation covers the full set anyway. A tool call that is still running is not hung.
