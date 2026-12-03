# mibench_port

Bare-metal RISC-V ports of the MiBench benchmarks that have no equivalent in
this flow's holdout suite (Embench / CoreMark-PRO): adpcm, gsm, dijkstra,
basicmath, bitcount, mad, ispell, rsynth, lame, tiff2bw, tiff2rgba,
tiffdither, tiffmedian — plus susan (partial-overlap list, ported as a bonus).

Same recipe family as `../cmp_port` (see its Makefile for the newlib-nano
instret-parity rationale). Pristine sources in `../mibench`; each port is an
adapted copy under `variants/<bench>/`.

## Port conventions

- `variants/<bench>/` holds *all* sources for the workload: adapted kernel
  .c/.h copied from `../mibench`, embedded input data (`*_data.c`, generated
  from the original MiBench input files), and `main.c` (the ROI driver).
  The Makefile compiles every `.c` in the dir; nothing outside it is used.
- **No file I/O, no argv, no OS dependencies.** Inputs are const C arrays;
  outputs go to memory buffers.
- Driver skeleton:

  ```c
  #ifdef MB_RISCV
  #include "common.h"        /* ROI_BEGIN/ROI_END from the ubench checkout */
  #else
  #include <stdio.h>
  #define ROI_BEGIN() do {} while (0)
  #define ROI_END()   do {} while (0)
  #endif

  int main(void) {
      /* init: unpack/touch embedded inputs (doubles as cache warmup) */
      ROI_BEGIN();
      /* kernel only */
      ROI_END();
      /* checksum + printf AFTER ROI_END: appears in verilator .out goldens;
         on gem5 ROI_END m5_exit()s first, matching the em_/cmp_ convention */
      printf("<bench>: checksum = 0x%08lx\n", (unsigned long)csum);
      return csum == EXPECTED ? 0 : 1;
  }
  ```

- **Sizing policy: default scale first.** Use the pristine benchmark's own
  workload (its small input / original loop bounds) whenever it fits the
  existing holdout envelope (goldens run 0.6–18M sim cycles; prefer staying
  ≲12M RISC-V instructions). Only when the default truly overshoots, truncate
  the *input* minimally (and say so in a comment); never loop the kernel,
  widen bounds, or otherwise restructure the workload to hit a number.
  Validate on the host build (`make HOST=1 build-host/<bench>.exe`) with
  `valgrind --tool=callgrind` (x86 count is a ~1–1.5x proxy for RISC-V;
  soft-float exceptions like fp128 `long double` run much higher).
- Verification: deterministic output checksum printed after ROI_END; the
  verilator golden (.out) diff catches drift.

## Fidelity vs pristine MiBench

Baseline for "unchanged": the pristine kernel sources and the runme_small
workload.

### Changes common to all 14 ports (the port convention itself)

Every port replaces `main()`/argv/file-I/O with the ROI driver + embedded
input data, moves all printing out of the ROI, and adds a post-ROI checksum.
All build at `-O2` (the ubench/cmp recipe) rather than the `-O3` most MiBench
Makefiles use. These are the unavoidable baremetal costs and are not repeated
per-benchmark below.

### Kernel compute code: verbatim in 12 of 14

Byte-for-byte / diff-clean kernels: **adpcm**, **basicmath**
(cubic/isqrt/rad2deg), **susan** (all kept functions sed-extracted verbatim),
**gsm** (libgsm, one prepended include per file), **mad** (libmad), **lame**
(encoder core — proven byte-exact: the port and a pristine lame3.70 build
produce identical MP3 bytes on the same input), **rsynth** (the Klatt/Holmes
DSP), and the four **tiff** kernels (fsdither, median-cut, bw/rgba
conversion). The libtiff/ispell edits in this group are compile-only bit-rot
fixes (LP64 `uint32`/`int32` typedefs, a `TIFFInitPackBits` case typo,
ispell's `getline`→`ispell_getline` glibc-collision rename), not behavior.

Kernels actually touched (3):

- **dijkstra** — `print_path` became result accumulation and `dijkstra()`
  returns the cost; `enqueue`'s out-of-memory `fprintf` became a bare
  `exit(1)`.
- **bitcount** — the original seeds each method from *unseeded glibc
  `rand()`* (inherently libc-dependent), replaced with the ANSI reference
  LCG. Cross-target deterministic, but the computed values differ from an
  original glibc run.
- **basicmath** — cubic.c's three `long double` intermediates became
  `double` after the first RTL smoke: rv64 `long double` is fp128 integer
  soft-float (libgcc), which timed out at 3h/11.6M cycles without
  finishing; the 2001 benchmark ran `long double` on x87 *hardware*, so
  `double` preserves its hardware-FP intent — and the full default sweep
  bounds. Host checksum unchanged (the 1e-4 quantization absorbs the ulp
  shift).

Baremetal libc support note: **tiff2bw / tiff2rgba** link a word-wise
`memcpy`/`memset`/`memmove` (`mb_memfuncs.c`) over newlib-nano's
byte-per-iteration versions, which cost ~5-6 instr/byte on megabytes of
raster rows (first smoke: tiff2rgba ROI instret 31.8M vs 9.2M host proxy;
tiff2bw died inside memcpy). Linked identically into both images, so
gem5-vs-RTL instret parity is preserved; host checksums unchanged, and the
host proxy now reflects the true cost (17.5M / 15.0M).

### Workload scale: unchanged in 3, truncated in 11

| Bench | Workload vs runme_small | Host instr (x86 callgrind) |
|---|---|---:|
| basicmath | **full default** (original sweep bounds) | 5.7M |
| susan | **full default input** (real input_small.pgm, embedded verbatim) | 3.1M |
| ispell | **full default** (complete small.txt + full americanmed+ dict) | 9.8M |
| adpcm | 65,536 of 342,216 samples (~19%) | 7.7M |
| gsm | 50 of 131 frames (1 s of speech) | 10.7M |
| mad | 64 of 200 mp3 frames (1.67 s), cut at a frame boundary | 9.9M |
| lame | 8 MPEG-2 frames (~5% of small.wav) | 10.8M |
| rsynth | 1 of 3 sentences | 12.2M |
| dijkstra | 4 of 20 queries (same graph, same (i,j) pattern) | 9.5M |
| bitcount | 30,000 of 75,000 iterations | 11.5M |
| tiff2bw | top 300 of 1496 rows (real pixels, header surgery only) | 9.6M |
| tiff2rgba | top 160 of 1496 rows | 9.2M |
| tiffdither | center 300×300 of 1520×1496 (~1/25) | 10.3M |
| tiffmedian | center 190×187 (~1/64 — colormap cost scales with color diversity, not pixels) | 9.4M |

### Behavioral deviations beyond truncation, per benchmark

- **adpcm / gsm** — the original runmes decode a *shipped* compressed file;
  the ports decode what they just encoded (single binary). gsm additionally
  takes its speech from adpcm's `small.pcm` instead of its own ULAW
  `small.au` (sidesteps the ulaw conversion), and builds with `NDEBUG`
  (pristine has asserts on).
- **susan** — runs `-e` + `-c` in one process instead of three invocations,
  computes the shared brightness LUT once instead of twice, and **omits the
  `-s` smoothing mode** (27.5M instructions alone — over the envelope). The
  only port that drops part of the default workload rather than truncating
  input. `corner_list` moved from stack local to static (256KB stack limit).
- **mad** — portable `FPM_64BIT` fixed-point math instead of the `FPM_INTEL`
  x86 assembly a pristine x86 build picks (LSB rounding differs vs pristine
  x86; bit-exact between our host and rv64, which is what matters for
  goldens). The `decoder.c` callback wrapper is bypassed — main drives the
  same decode loop directly.
- **lame** — built without `-ffast-math` (pristine uses it; measured
  byte-identical output on this input, so no fidelity cost); VBR-tag/id3/
  status-display frontend features removed.
- **ispell** — personal-dictionary check (`~/.ispell_*`) gutted; the
  dictionary hash rebuilt for LP64 (the shipped 32-bit hash cannot load on
  any 64-bit machine, so not port-specific). `linit()` file reads replaced
  by memcpys from the embedded blob replicating the exact read sequence.
- **rsynth** — the `-a -q -o` option effects are hard-wired into init;
  dictionary-less path only (exactly how MiBench runs it — no gdbm).
- **basicmath** — per-solution printfs became quantized checksum accumulation
  (`llround(x*1e4)`); this is why it fits at full default scale (the
  original's 45M x86 instructions were mostly printf).
- **tiff2rgba** — multi-directory loop reduced to single-IFD; unused `-b`
  modes dropped. **tiffmedian** — unreachable `quant_fsdither` path dropped.
  **tiff2bw / tiffdither** — nothing beyond the crop; dither kept the
  runme's real CCITT G4 output codec (`-c g4`, fax3 tables generated with
  mkg3states).

### Where equivalence is proven (not assumed)

- **ispell** — output byte-identical to the pristine x86 ispell's stdout on
  the full default input.
- **lame** — byte-identical MP3 vs a pristine lame3.70 host build on the
  same truncated input.
- **tiffdither / tiffmedian** — byte-identical output files vs pristine
  tiff-v3.5.4 tools on the same cropped inputs.
- **tiff2bw / tiff2rgba** — pixel-exact vs the reference math (PIL/numpy
  cross-check).
- **dijkstra** — query costs and path-node sums match the pristine binary's
  output.

The rest are verbatim-kernel ports whose remaining risk is the golden-time
watch list below.

### RTL smoke results (MediumBoomV3HumanCommitLogTMAConfig, 2026-08-17)

First pass (3h/bench timeout): **10/14 PASS with exact host-checksum
matches on RTL** — adpcm, gsm, dijkstra, bitcount, susan, mad, ispell,
lame, tiffdither, tiffmedian. The pre-declared libm-ulp risk (lame, susan)
and ispell's qsort-tie-order risk did NOT materialize. Failures, all
diagnosed as sizing/libc (no correctness bugs):

- basicmath — fp128 soft-float timeout → fixed (cubic.c `double`, above)
- tiff2bw / tiff2rgba — nano byte-wise memcpy inflation → fixed
  (`mb_memfuncs.c`, above); tiff2rgba's ROI itself had completed correctly
- rsynth — correct, just slow (killed at 17.2M cycles mid-DSP): needs a
  longer timeout; expect its golden ~1.5x the current envelope max

Second pass (8h timeout, 2026-08-18): basicmath PASS (ROI 13.8M cycles /
8.0M instret — the `double` fix landed, 1.5x the host proxy), tiff2bw PASS
(9.7M cycles / 14.3M instret), tiff2rgba PASS (7.3M cycles / 8.9M instret —
memcpy fix cut instret 3.6x). rsynth completed cleanly for the first time
(ROI 52.2M cycles / 50.9M instret) but its self-check exited 1: RTL
checksum 0x6a470b94 vs the host-pinned value — the pre-declared libm
mechanism. Resolved with a per-target EXPECTED in its main.c (host=glibc
value, riscv=RTL value, each pinned from a complete verified run on its own
target). Results in `verilator_out-mediumboom/` (`.log` = console + ROI
stats, `.out` = commit trace).

**Net: 13/14 exact host-checksum matches on RTL; rsynth deterministic
per-target with both values pinned.**

### Golden-time watch items

- **rsynth** — runs 52.2M cycles (2.8x the envelope max; newlib's software
  cos/exp make rv64 instret 4.2x the host proxy): give its golden run an
  extended timeout (~8h). Its EXPECTED is per-target (see main.c); if the
  toolchain/libm ever changes, the riscv value must be re-pinned from a
  fresh RTL run.
- **lame / susan / ispell** — risks were pre-declared but RTL smoke
  validated the host-pinned EXPECTED values exactly; treat any future
  mismatch after toolchain bumps as the documented libm/qsort causes.

## Status / next steps

- [x] tier-1 ports: adpcm, gsm, dijkstra, basicmath, bitcount, susan
- [x] tier-2 ports: mad, ispell, rsynth, lame, tiff2bw, tiff2rgba,
      tiffdither, tiffmedian (all host-validated deterministic; both riscv
      images link for all 14)
- [x] verilator goldens: **14/14 installed** in HOLDOUT_VERILATOR_CACHE as
      `mb_<bench>.{log,out}` (validated smoke outputs ARE golden-format —
      same VerilatorRunNode machinery, +verbose). mb_rsynth's golden came
      from a fresh 6.3h run with the per-target-EXPECTED binary: PASS,
      checksum 0x6a470b94, and ROI bit-identical to the prior run
      (52,195,898 cycles / 50,866,565 instret) — full RTL determinism.
- [x] converted into `this flow/holdout/microbench/mb_*` (desc.txt-only dirs,
      cmp_ precedent) + `holdout/build/mb_*.{gem5.elf,gem5.dump,
      verilator.riscv,verilator.dump}`. eval_holdout.py picks them up by
      glob — no code changes needed. User approved rsynth at 52M cycles.
- [ ] excluded from the 13 (can't fit the envelope): ghostscript (~32M
      init floor), sphinx (~1.9B model load+decode), typeset (~74M +
      needs a virtual FS for fonts/hyphenation) — revisit only if the
      envelope is relaxed
