# Licenses in ubench/

- The 40 microbenchmark programs (`<B>/bench.c`, `desc.txt`, `rand_c_arr.py`) come
  from VerticalResearchGroup/microbench and are under the MIT license in
  [LICENSE.microbench](LICENSE.microbench).
- `m5op.S` and `gem5/` are from gem5, under gem5's BSD 3-Clause license.
- `libgloss_htif.a` is a prebuilt, debug-stripped build of
  [ucb-bar/libgloss-htif](https://github.com/ucb-bar/libgloss-htif) (the HTIF
  runtime Chipyard ships as `toolchains/libgloss`), and `htif_nano.specs` is that
  project's `util/htif_nano.specs` unchanged. Both are under its BSD 3-Clause
  license, reproduced in [UPSTREAM_LICENSE.libgloss-htif](UPSTREAM_LICENSE.libgloss-htif).
  How to rebuild the archive: [README_PINNED.md](README_PINNED.md#libgloss_htifa).
- `htif.ld` is derived from libgloss-htif's `util/htif.ld` (same license), rewritten
  for the pinned layout.
- Everything else here (the pinned-layout runtime `crt0.S`, `syscalls_nosemi.c`,
  `link_gem5.ld`, `common.h`, `riscv.h`,
  `riscv_encoding.h`, `roi_gem5.c`, `roi_verilator.c`, `port_io.*`,
  `check_pinned_layout.py`, `Makefile`, `compile.sh`, `README_PINNED.md`) is ours,
  under the BSD 3-Clause license in [../LICENSE-BSD-3-Clause](../LICENSE-BSD-3-Clause).

See [../LICENSE.md](../LICENSE.md) for the whole benchmarks directory.
