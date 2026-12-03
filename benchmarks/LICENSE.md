# Benchmark licenses

This directory is **not** covered by the repository's top-level `LICENSE`. It is a collection of separately
licensed programs, distributed alongside the simulators but not part of them: the simulators load these programs as
separate executables and do not include or link their code. Every component keeps its own license, listed below.

- **Third-party benchmarks** keep their upstream licenses. Each port directory carries the upstream notice, either
  in the source headers or in a copied file named `UPSTREAM_*`. Our changes to a third-party program (ROI driver
  `main.c`, I/O removal, input sizing) are released under that program's license.
- **Our own files** (the 50 generated microbenchmarks, the pinned-layout runtime, build scripts and Makefiles,
  `manifest.json`) are released under the BSD 3-Clause license in [LICENSE-BSD-3-Clause](LICENSE-BSD-3-Clause),
  except where a file says otherwise.
- **`bin/`** holds the compiled programs. Each image is a build of the sources listed for it below and is covered by
  the licenses of those sources and of the runtime linked into it.

None of the benchmarks are SPEC-derived, and no SPEC material is included.

## Training programs (98)

| Programs | Location | Origin | License |
|---|---|---|---|
| 36 classic microbenchmarks (`CCa` ... `STc`) | `src/ubench/` | [VerticalResearchGroup/microbench](https://github.com/VerticalResearchGroup/microbench) | MIT (`src/ubench/LICENSE.microbench`) |
| Pinned-layout runtime (`crt0.S`, `link_gem5.ld`, `common.h`, `roi_*.c`, `port_io.*`, `check_pinned_layout.py`) | `src/ubench/` | ours | BSD-3-Clause |
| `m5op.S`, `gem5/` headers | `src/ubench/` | gem5 | BSD-3-Clause (gem5) |
| `libgloss_htif.a` (prebuilt), `htif_nano.specs`, `htif.ld` (derived) | `src/ubench/` | [ucb-bar/libgloss-htif](https://github.com/ucb-bar/libgloss-htif) | BSD-3-Clause (`UPSTREAM_LICENSE.libgloss-htif`) |
| 50 generated microbenchmarks (`G_*`) | `src/generated_bench/microbench/` | written by an LLM agent in CHIA's benchmark-generation loop | BSD-3-Clause |
| 12 ported programs (`tb_duff tb_petrinet tb_prime tb_lift tb_audiobeam tb_fmref tb_epic tb_h264_dec tb_filterbank lv_exptree lv_salsa20 bb_levenshtein`) | `src/val_port/variants/` | see "Ported programs" | per program |

## Holdout programs (38)

| Programs | Location | Origin | License |
|---|---|---|---|
| 10 ported programs (`tb_recursion tb_lms tb_iir tb_binarysearch tb_anagram tb_powerwindow lv_floyd_warshall lv_gemm lv_towers bb_whetstone`) | `src/val_port/variants/` | see "Ported programs" | per program |
| 19 `em_*` | `src/holdout/microbench/` | [Embench-IoT](https://github.com/embench/embench-iot) | GPL-3.0-or-later (most files), some MIT / Apache-2.0: see each file's `SPDX-License-Identifier` |
| 8 `cmp_*` | `src/cmp_port/`, sources in `src/coremark-pro/` | [CoreMark-PRO](https://github.com/eembc/coremark-pro) | Apache-2.0, plus EEMBC's trademark agreement for the name CoreMark-PRO (`src/coremark-pro/LICENSE.md`); results from these ports are **not** CoreMark-PRO scores |
| `mb_susan` | `src/mibench_port/variants/susan/` | MiBench ([embecosm/mibench](https://github.com/embecosm/mibench)) | **research use only, not for sale, UK patent notice** (`UPSTREAM_LICENSE`): see the note below |

## Ported programs (22)

| Origin | Programs | License |
|---|---|---|
| LLVM test-suite, `SingleSource/Benchmarks/Polybench` | `lv_floyd_warshall lv_gemm` | Ohio State University PolyBench license, BSD-style (`UPSTREAM_LICENSE`) |
| LLVM test-suite, `Misc` | `lv_salsa20` | free-use notice in the source header (`UPSTREAM_LICENSE.TXT`) |
| LLVM test-suite, `McGill`, `Stanford` | `lv_exptree lv_towers` | LLVM test-suite license (Apache-2.0 with LLVM exception, legacy NCSA; `UPSTREAM_llvm-test-suite_LICENSE.TXT`) plus the directory notes copied as `UPSTREAM_*` |
| TACLeBench | `tb_anagram tb_audiobeam tb_binarysearch tb_duff tb_epic tb_filterbank tb_fmref tb_h264_dec tb_iir tb_lms tb_petrinet tb_prime tb_recursion` | permissive per-file terms in the source headers (`tb_h264_dec`: `UPSTREAM_copyright.txt`; `tb_filterbank`: MIT; `tb_lms`: ISC; `tb_anagram`: alterations must be marked, which the port does with `PORTED` comments) |
| TACLeBench | `tb_lift` | GPL-3.0-or-later |
| TACLeBench | `tb_powerwindow` | GPL (see source headers) |
| BEEBS | `bb_levenshtein bb_whetstone` | GPL-3.0-or-later (`UPSTREAM_BEEBS_COPYING`) |

**Restricted: `mb_susan`.** Unlike every other program here, SUSAN is not open source. Its notice (kept in
`src/mibench_port/variants/susan/UPSTREAM_LICENSE` and in its source headers) allows passing it on only with that
notice intact, restricts use to research purposes, forbids selling it, and cites a UK patent on the algorithm. It is
included as one of the holdout programs under those terms. If they do not suit your use, delete
`src/mibench_port/variants/susan/` and `bin/mb_susan.riscv`, and remove `mb_susan` from `manifest.json` and the
corpus lists (`configs/*/corpus.json`, `traces/corpus_v1.json`); everything else runs on the remaining 135 programs.

## Cycle counts and traces

The RTL cycle counts in `manifest.json`, and any golden traces you generate, record runs of these programs on BOOM
RTL. Our part of them is released under BSD-3-Clause. Program output of a third-party benchmark remains subject to
that benchmark's license.
