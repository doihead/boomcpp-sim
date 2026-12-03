# Licenses in generated_bench/

- `microbench/G_*`: microbenchmarks written by the flow's benchmark-generation
  agent, under the BSD 3-Clause license in [../LICENSE-BSD-3-Clause](../LICENSE-BSD-3-Clause).
- `microbench/lv_*`, `tb_*`, `bb_*`: agent-readable copies of the ported real
  programs, each under its upstream license (source headers and `UPSTREAM_*` files;
  table in [../LICENSE.md](../LICENSE.md)).
- `suite.json` and the RTL goldens in `verilator-*/`: BSD 3-Clause, with the caveat
  on third-party program output in [../LICENSE.md](../LICENSE.md#rtl-goldens).
