# Pinned link layout for the ubench suite (tentative, 2026-09-09)

Goal: every instruction and data item the ROI touches sits at the SAME address
with the SAME bytes in the gem5 image and the Verilator image, so fetch-packet
boundaries, I$/D$/L2 set indices and branch-predictor indexing agree by
construction.  Changes are confined to the build (no per-bench edits):

- `common.h`: ROI_BEGIN/ROI_END are calls to `roi_begin()`/`roi_end()`.
- `roi_gem5.c` / `roi_verilator.c`: the former macro bodies, out of line.
  => main() compiles to identical bytes on both targets (same frame => same sp
  at kernel entry).
- `link_gem5.ld` / `htif.ld`: shared layout — runtime (crt/libc/libgloss) at
  0x80000000; bench text at 0x80010000 followed by the two ROI markers in fixed
  512-byte slots and libm; bench sdata/sbss/rodata/data/bss at 0x80400000 with
  gp = 0x80400800; heap base 0x84000000; stack top 0x87FF8000 on both (matches
  libgloss_htif's sp = __heap_end + 0x8000).  bss-clearing loops are disabled
  (both simulators zero memory) so no runtime-dependent pass runs pre-ROI.
- `Makefile`: bench.c -> named `<B>.<target>.bench.o`, ROI markers ->
  `<target>.roi.o` (the scripts place by object name); `-T htif.ld` passed
  explicitly (the specs file's `-dT htif.ld%s` never found the local copy);
  `make check` runs `check_pinned_layout.py`.
- `check_pinned_layout.py`: per bench, asserts identical address+bytes for
  bench text (incl. main; only tolerated diff = immediates of calls into the
  unpinned runtime, reported), identical bench data sections, identical gp /
  heap base / stack top, and identical crt sp adjustment before main.

Status: 90/90 benches (36 seed + 4 excluded + 50 generated) pass the static
check.  Runtime calls from bench code: malloc@main (MD, MM, MM_st),
memset@init_chain (G_l2_chase) -- all pre-ROI.  DPT/DPTd's `sin` is now pinned
(libm in the bench region).  NOT yet done: functional run of both images on
the cluster (was down at the time) and golden regeneration.

## Functional smoke test (2026-09-10, cluster)
gem5 (iter 444 source) and Verilator (fresh MediumBoomV3HumanCommitLogTMAConfig build, 178 s on the
chipyard node; artifact pickled at tmp/tma_gem5/pinned_smoke/artifact_mediumboom_tma.pkl) both ran 8/8
pinned images to completion: EM1 DPT MD MIP CCa STc CRm G_l1d_chase.  ROI stats + TMA block present on
the RTL; committed instruction counts identical on both sides for 7/8 (G_l1d_chase differs by 3, as before).
New-vs-new cycle error: EM1 +0.00, DPT +0.30, MD -3.06, MIP +3.46, CCa +0.44, CRm +3.51, G_l1d_chase -6.82,
STc +34.81 (RTL 50,448 -> 34,876 with the new layout; gem5 unchanged at ~49.6K -> a real frontend model gap
that the old mismatched layouts were masking).  Outputs: tmp/tma_gem5/pinned_smoke/{gem5,rtl}.

## Adopted 2026-09-10 (this directory is now the canonical copy)
- Layout widened for the holdout ports: runtime 128 KiB, bench text from
  0x80020000, bench data 0x80400000 (28 MiB), heap 0x82000000, 1 MiB stack
  (top 0x87F00000, `__stack_shift = 20`).
- libc data addressed directly by benchmark code -- `_ctype_` (ctype table)
  and `_impure_ptr`/`_impure_data` (newlib reent: errno, stdio) -- is pinned in
  a 1 KiB slot at the start of the bench data region (`.libc.pinned`); the
  runtime region excludes those two archive members.
- Multi-source benchmark dirs: every `<B>/*.c` -> `build/obj/<B>.<src>.<target>.bench.o`.
- Holdout ports (`cmp_port`, `mibench_port`) use the same
  recipe against this directory's scripts (`make check` there too).
- `bench_suite._UBENCH_SUPPORT` copies the new files into bench-gen workspaces.
- Status: 40 seed + 50 generated + 19 embench + 9 CoreMark-PRO + 14 MiBench
  images pass `check_pinned_layout.py`.  Previous images kept as
  `build.pre-pinned-20260910` next to each build dir.

## 2026-09-15: gem5 runs past ROI_END (functional result check)
- `roi_gem5.c`: `roi_end()` is `m5_work_end()` only (no `m5_exit`).
- `syscalls_nosemi.c`: `_exit(code)` -> `m5_exit(code)`, so the gem5 run ends
  after `main()` returns and the program's exit status (the driver's checksum /
  self-check verdict) is the m5_exit code; the post-ROI checksum line reaches
  the gem5 terminal (`<outdir>/*.terminal`).
- Layout: unchanged (runtime region only; every bench image still passes
  `check_pinned_layout.py`; Verilator images are byte-identical, so existing
  goldens stay valid).  ROI stats unchanged: the config dumps+resets at
  workend (first stats block); the post-ROI tail is a second block that every
  consumer ignores.  `this flow/run_compare.py` compares the gem5 result line
  and exit status with the golden's line (`result_ok`), and the holdout gate
  fails on a mismatch.

## 2026-09-15: pinned libc slots
Motivation: relinking the gem5 runtime (the ROI change above) moved every
gem5 cycle count on the holdout suite (em_tarfind +27 %) with the RTL goldens
unchanged -- libc code executed inside the ROI (newlib-nano's 16-byte
`memset` loop, malloc, str*) was in the unpinned runtime region, at different
addresses in the gem5 and Verilator images and at different addresses after
every relink.
- `link_gem5.ld` / `htif.ld`: the 35 libc_nano members benchmark code calls
  inside the ROI (mem*, str*, malloc family, sbrk_r, errno, atoi, strtol,
  qsort, assert, abort, getenv) each get a fixed 2 KiB slot after libm in the
  bench text region (`__libc_pin_start .. __libc_pin_end`); `_sbrk` (runtime-
  provided, bodies differ) gets an address-only 512 B slot; mallocr's state
  and assert's strings are pinned in the bench data region.  The runtime
  rules EXCLUDE_FILE these members.  Not pinned: `exit` (body depends on the
  runtime's atexit machinery; failure paths only) and stdio (used inside the
  ROI only by the cmp_* and some mb_* ports -- see check notes).
- `syscalls_nosemi.c`: `_sbrk` lives in `.pinned.sbrk`.
- `check_pinned_layout.py`: per-slot byte check for members linked into both
  images (call immediates and PC-relative refs to runtime DATA such as errno
  tolerated and noted), address check for every pinned symbol, notes for
  slots linked on one side only.
- Status: 40 seed + 50 generated + 42 holdout + 9 cmp + 14 mb + 34 val pass.
  All Verilator images changed -> every golden regenerated
  (`build_verilator_cache.py --suites seed generated holdout val`); previous
  caches kept as `*.pre-libcpin-20260915`.


## 2026-09-16: shared pinned stdio shim (`port_io.{h,c}`)
Problem: CoreMark-PRO's MITH harness printed inside the ROI (`al_printf` ->
`vprintf` -> `write`), and several MiBench ports formatted through libc
there.  Beyond being unpinned code, the write itself differs by construction
between the images (HTIF tohost round-trip on the RTL vs a UART store on
gem5), so pinning libc's stdio would not have fixed it; after the libc
pinning relink, cmp_zip_sml's gem5 cycles still moved 9 % while the RTL's
did not.
- `port_io.{h,c}` (moved here from val_port): pinned, libc-free printf-family
  / sprintf / puts / fwrite / PRNG (rand, rand48) / file-I/O-stub shims.  In
  the ROI, printed text is folded into `vp_hash` and kept in a 64 KiB buffer;
  `vp_io_flush_passthrough()` (called right after `ROI_END()`) writes the
  buffer with the real libc and switches to passthrough, so a harness's
  post-ROI report (MITH's `-- Done:<crc>` lines) still reaches the golden.
- Injected with `-include $(UBENCH)/port_io.h` into every benchmark/harness
  source of val_port, cmp_port and mibench_port (never into the checksum-
  printing driver, never into port_io.c itself); linked as `port_io.<target>.
  bench.o` (pinned bench text).  cmp_port: the flush hook lives in the
  vendored, port-modified `coremark-pro/mith/al/src/th_al.c`.
- Result: the checker's "runtime calls from bench code" for the ports now
  show only the post-ROI passthrough path, `exit` on failure paths and one
  init-time `sscanf` (cjpeg).  Images of cmp/mb/val changed -> their 57
  goldens regenerated (previous: `*.pre-shim-20260916`); em_* untouched.

## libgloss_htif.a

The Verilator images link the HTIF runtime (crt0, HTIF syscalls, printf) from
`libgloss_htif.a`, a prebuilt build of
[ucb-bar/libgloss-htif](https://github.com/ucb-bar/libgloss-htif) (Chipyard's
`toolchains/libgloss`). It is vendored because the riscv-tools toolchain does not
ship it. `htif_nano.specs` is that project's `util/htif_nano.specs`, unchanged;
`htif.ld` started from its `util/htif.ld`. License:
[UPSTREAM_LICENSE.libgloss-htif](UPSTREAM_LICENSE.libgloss-htif).

The shipped archive was built with `riscv64-unknown-elf-gcc 13.2.0` and its debug
info stripped. Rebuilding from upstream commit `39234a1` (and from `177ce07`, the
latest at the time of writing) gives byte-identical code and data in every
object. To rebuild:

```bash
git clone https://github.com/ucb-bar/libgloss-htif.git && cd libgloss-htif
git checkout 39234a1
mkdir build && cd build
../configure --host=riscv64-unknown-elf     # riscv64-unknown-elf-gcc on PATH
make
riscv64-unknown-elf-strip --strip-debug libgloss_htif.a
cp libgloss_htif.a <repo>/benchmarks/ubench/
```

Then rebuild the benchmarks and compare against your previous images with
`python build_benchmarks.py --verify <old build dirs>` (in `flow/`). Only the
code and data matter for the goldens; debug info never reaches the loaded image.
