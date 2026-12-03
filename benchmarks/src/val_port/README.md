# val_port

**2026-09-24:** half of these ports (17 long + 5 small, alternating by iter-606
alignment within each group; `moved_to_train-20260924.json` / `moved_to_train.txt`) was moved into the
TRAINING suite (`../move_val_to_train.py`); the Makefile skips those names, their
images/goldens now live under `../generated_bench/`, and the validation set is
the remaining 22.  Sources for all 44 stay in `variants/`.

Bare-metal RISC-V ports of the validation suite: the **long half** (34 programs from
TACLeBench and the LLVM test-suite `SingleSource/Benchmarks`, unrelated to every
holdout bench, sized into the 1–25 M retired-instruction window; selection:
`tmp/valbench/long_half_shorterlist.md`) and the **micro half** (10 small kernels
from TACLeBench, BEEBS and LLVM, sized into 100–300 K, matching the training
suite's upper quartiles; see PORTS.md).  Pristine
checkouts (to be vendored into the chia benchmarks submodule):
`tmp/valbench/tacle-bench` = https://github.com/tacle/tacle-bench.git @ c6a0d73,
`tmp/valbench/beebs` = https://github.com/mageec/beebs.git @ 049ded9,
`tmp/valbench/llvm-test-suite` = https://github.com/llvm/llvm-test-suite.git @ 85dc667
(sparse checkout of SingleSource/Benchmarks).  How the set was chosen:
`selection/` (the selection rationale, candidate/shortlist tables and the sizing
script; not included in this release); retrospective train-vs-val evidence: `eval/`.

Same PINNED-LAYOUT recipe as `../mibench_port` / `../cmp_port`
(`ubench/README_PINNED.md`): gem5 and Verilator images place every bench
instruction and data item at identical addresses; `make check` verifies.

## What differs from mibench_port

- **Pristine program sources are used unmodified.**  The Makefile compiles
  every non-`main.c` source with `-Dmain=vp_main -include support/port_io.h`:
  the program's `main()` becomes `vp_main()`, and its stdio / PRNG calls are
  redirected to `ubench/port_io.c` (shared with cmp_port/mibench_port) — a pinned, libc-free shim that formats
  `printf`-family output into a running FNV-1a checksum (`vp_hash`), does real
  formatting for `sprintf`/`snprintf`, and replaces `rand`/`random` with a
  fixed LCG (and `lrand48`/`seed48` & co. with the POSIX 48-bit LCG).  So nothing from the unpinned runtime executes inside the ROI on
  stdio's account, and the program's printed output becomes a deterministic
  checksum.  (`%f` prints as fixed-point text, `%p` as `(ptr)`, `%Lf` as
  `(ld)`; `malloc`/`free`/`mem*`/`str*` stay libc, as in the holdout ports.)
- **`variants/<w>/main.c` is the ROI driver** and keeps the real `printf`
  (it is compiled without the macros).  `variants/<w>/port.mk` may set
  `<w>_CFLAGS` (dataset macros, `-ffp-contract=off`, ...).
- **Sizing image**: `<w>.spike.elf` (plain newlib + `pk`, `rdinstret` ROI,
  `rv64gc`).  `make size` prints every workload's exact RISC-V ROI instruction
  count and checksum on the head node — no cluster needed.  Use it to pick the
  size argument / repeat factor / constant, then paste the checksum into
  `EXPECTED`.

## Driver conventions

LLVM test-suite program (size by argument when the program takes one):

```c
#include "port.h"
#define EXPECTED 0x...ULL            /* from `make size` */
int main(void)
{
    static char *argv[] = { "hash", "5000", 0 };
    int rc;
    vp_io_reset();
    ROI_BEGIN();
    rc = vp_main(2, argv);           /* the whole pristine program */
    ROI_END();
    printf("lv_hash: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}
```

TACLeBench program (`<b>_init` / `<b>_main` / `<b>_return`):

```c
#include "port.h"
extern void epic_init(void); extern void epic_main(void); extern int epic_return(void);
extern int epic_image[];             /* principal output buffer */
#define REPEAT 1                     /* >1 only to reach the 1 M floor */
int main(void)
{
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { epic_init(); epic_main(); }   /* = pristine main()'s work */
    ROI_END();
    r = epic_return();               /* TACLe self-check: must stay 0 (also with REPEAT > 1) */
    /* FNV-1a over the output buffer (bit patterns for floats) AFTER ROI_END */
    ...
}
```
BEEBS program (`bb_*`; pristine `lib<b>.c` + pristine `support.h` copied into the
variant dir): same shape, following BEEBS's own `support/main.c` --
`REPEAT x { initialise_benchmark(); result = benchmark(); }` in the ROI,
`verify_benchmark(result)` after `ROI_END()`, checksum over `result` plus the
global state the program leaves behind (BEEBS programs print nothing).

No pre-ROI warm-up call of `<b>_init()`: TACLe inits are not always
idempotent (epic's is not).  With `REPEAT > 1`, `<b>_return()` must still
report 0; if it does not, the init is not re-runnable -- keep `REPEAT 1` and
report the shortfall rather than restructuring.
```
```

Rules (mirroring the mibench_port README):

- No file I/O, no OS dependencies; everything the workload needs is under
  `variants/<w>/` (adapted copies + `main.c` [+ `port.mk`]).
- Nothing prints inside the ROI (the shim hashes instead); the checksum line
  is printed after `ROI_END()` -- with `%016lx` / `(unsigned long)`: the
  targets' newlib-nano printf has no `%ll` support (prints garbage) (Verilator golden `.out` diff = drift check;
  on gem5 `roi_end()` exits first).
- **Sizing policy**: prefer the pristine workload; if it is outside 1–25 M,
  use the program's own size argument, else its dataset macro, else edit the
  single hardcoded size/iteration constant in the adapted copy (say so in a
  comment at the top of that file); for TACLe programs below 1 M, repeat
  `init+main` (`REPEAT`).  Never restructure the kernel.
- rv64 needs 8-byte-aligned pointers/doubles: a program's own bump allocator
  that rounds to 4 (TACLe anagram, audiobeam -- written for 32-bit targets)
  traps with store-address-misaligned on BOOM/gem5 (spike+pk hid it by
  emulating).  Round such allocators to 8 and align the heap array (edit,
  documented).
- Source edits to pristine files are limited to: removing `exit()` calls that
  would skip `ROI_END`; neutralizing wall-clock calls; the sizing constant;
  and, when the program prints nothing, ONE result print of its output state
  after the computation (so the golden `.out` carries the result, not just
  completion).  Record every edit in the file's header comment.

## Workflow

```
make -j8 all spike      # gem5 + Verilator + spike images for every variants/*
make size               # exact ROI instret + checksum per workload (spike+pk)
make check              # pinned-layout check (ubench/check_pinned_layout.py)
```
Goldens for CONFIG_SLUG are produced on the cluster like the holdout's
(`ensure_verilator_cache` / `run_verilator_golden`).
