# val_port ports (long half of the validation set)

**2026-09-24:** the benches listed in `moved_to_train.txt` (17 long + 5 small,
alternating by iter-606 alignment within each group) are now TRAINING benches ("ported" in the agent's bench
list); the tables below still document all 44 ports.

Status 2026-09-15: 34/34 build as pinned gem5 + Verilator images and pass `check_pinned_layout.py`. ROI instret = exact `rdinstret` under spike+pk (`make size`, rv64gc sizing image; the pinned images are rv64imafd). Checksums are what the driver prints after ROI_END (`EXPECTED` in each main.c). Goldens and gem5 runs: not yet (need the cluster).

| Bench | Source | Sizing | ROI instret | Checksum | Notes |
|---|---|---|---:|---|---|
| tb_lift | TACLe app/lift | REPEAT 3 | 1,321,005 | `0x1903180a707422d4` | lift_dbgCnt never reset: self-check holds only for REPEAT<=5 (phase coincidence) |
| tb_powerwindow | TACLe app/powerwindow | REPEAT 3 | 2,971,099 | `0xca80fde8a282c20d` | _return() is always 0 (no real self-check); checksum over the four outport structs |
| tb_epic | TACLe sequential/epic | REPEAT 1 (native) | 2,921,418 | `0xe356c488f4dda232` | checksum = output image (float bits) |
| tb_h264_dec | TACLe sequential/h264_dec | REPEAT 20 | 2,455,786 | `0x287217c719ac7e6d` |  |
| tb_anagram | TACLe sequential/anagram | REPEAT 1 (native); result print of the found phrase added | 1,170,612 | `0x11943d111128de7b` | bump allocator rounded to 8 bytes (rv64 alignment; pristine 4 trapped on BOOM/gem5); self-check compares the phrase |
| tb_filterbank | TACLe kernel/filterbank | REPEAT 1 (native); result print of y[] added | 3,430,142 | `0x2d2470ce757f002c` | self-check looks at y[0] only; the print covers the whole vector |
| tb_audiobeam | TACLe sequential/audiobeam | REPEAT 3 (max) | 3,700,886 | `0x6b1d723e79fe466e` | REPEAT 4 overflows its private bump heap; allocator rounded to 8 bytes (rv64 alignment; pristine 4 trapped on BOOM/gem5) |
| tb_fmref | TACLe sequential/fmref | fmref_numiters 2 -> 160 (edit); REPEAT 1 | 1,187,501 | `0x0cce17575a2a4cb9` | repeating main() only re-runs startup (static counter); >~160 overruns the 200-sample buffers |
| lv_richards | LLVM Misc/richards_benchmark | Count 10,000,000 -> 20,000; Qpktcountval/Holdcountval updated to the Count=20000 values (edits) | 7,798,604 | `0x25ebdae41ef8d224` | self-check passes (rc=0) |
| lv_deriche | LLVM Polybench deriche | SMALL dataset | 5,774,709 | `0xda130a71b5f51979` |  |
| lv_hash | LLVM Shootout/hash | argv N = 5000 (pristine 3,500,000) | 6,294,983 | `0x083dce8e98125ddd` | sprintf in ROI goes to the pinned shim |
| lv_lists | LLVM Shootout/lists | argv N = 1000 (pristine 3,000,000) | 7,559,562 | `0x0d8293f0f88e9182` |  |
| lv_reedsolomon | LLVM Misc/ReedSolomon | LENGTH 150000 -> 60 (edit); result print added | 8,786,819 | `0x51d578c435571f81` | pristine prints nothing; random() -> shim LCG |
| lv_salsa20 | LLVM Misc/salsa20 | count 537,919,488 -> 60,000; offset set as upstream does for SMALL (edits) | 8,115,905 | `0x809762adce0dccdf` | self-check passes (rc=0) |
| lv_misr | LLVM McGill/misr | num_times 100000 -> 1000 (edit) | 4,376,926 | `0x3b0e7f2a102c4ab5` | seed48/lrand48 -> shim's POSIX 48-bit LCG (glibc-identical values) |
| lv_pi | LLVM Misc/pi | itot 40,000,000 -> 400,000 (edit) | 6,808,674 | `0x1f49d3aa46679246` |  |
| lv_evalloop | LLVM Misc/evalloop | outer repeat 100000 -> 300 (edit) | 8,013,299 | `0x389374aee63e8dbb` | computed-goto interpreter loop |
| lv_floyd_warshall | LLVM Polybench floyd-warshall | MINI dataset | 2,945,848 | `0xc2b4eea044b7dc21` | SMALL is 130 M |
| lv_nussinov | LLVM Polybench nussinov | SMALL dataset | 15,773,658 | `0x39afebf343c4a85f` |  |
| lv_gemm | LLVM Polybench gemm | SMALL dataset | 4,165,185 | `0xbe89ff34491fcf6f` |  |
| lv_cholesky | LLVM Polybench cholesky | SMALL dataset | 20,587,587 | `0x7357372a429e15ef` | never-taken sqrt errno fallback call site (libm) |
| lv_gramschmidt | LLVM Polybench gramschmidt | SMALL dataset | 7,372,666 | `0x30dd26f006085e89` | never-taken sqrt errno fallback call site (libm) |
| lv_jacobi_2d | LLVM Polybench jacobi-2d | SMALL dataset | 11,890,499 | `0x363ade23f3f548cd` |  |
| lv_heat_3d | LLVM Polybench heat-3d | SMALL dataset | 15,720,270 | `0x57b2a1fdc3875cf5` | port.mk omits -DFMA_DISABLED=1: upstream #if !FMA_DISABLED typo makes that build fail |
| lv_oscar | LLVM Stanford/Oscar | none (pristine, in range) | 12,192,128 | `0x2b26bec43a233b3f` | FFT |
| lv_puzzle | LLVM Stanford/Puzzle | repeat 100 -> 1 (edit) | 6,876,684 | `0x278925ee0cc00d58` |  |
| lv_towers | LLVM Stanford/Towers | repeat 100 -> 5 (edit) | 6,537,855 | `0xbff148cd7b1f80f0` |  |
| lv_chomp | LLVM McGill/chomp | nrow 8 -> 4 (edit) | 11,351,365 | `0x22122ad67d18305a` | libc scanf linked via dead modes, never called |
| lv_almabench | LLVM CoyoteBench/almabench | TEST_LENGTH 36525 -> 10 (edit) | 6,994,896 | `0xb3704471a7b9a66f` | argv does not size it (only -ga toggle) |
| lv_fbench | LLVM Misc/fbench | niter 1,000,000 -> 2000 (edit) | 10,669,588 | `0x9bf9efb36358d6c9` | FP self-check passes through the shim |
| lv_perlin | LLVM Misc/perlin | x-loop bound edit (~284 of 282,705 steps) | 10,579,923 | `0xa61b9d0e988274e7` |  |
| lv_heapsort | LLVM Shootout/heapsort | argv N = 40000 (pristine 8,000,000) | 11,986,605 | `0xf1f9cef9e8a7b041` |  |
| lv_treesort | LLVM Stanford/Treesort | repeat 100 -> 10 (edit) | 10,574,453 | `0x4268712dee3d7d07` | leaks nodes like the pristine (1.6 MB of heap) |
| lv_dhrystone | LLVM Dhrystone/dry | LOOPS 1e8 -> 120000; CLOCK off; result print added (edits) | 10,576,349 | `0x59570f61e02d914e` | pristine report is #if 0 |

34 benches; ROI instret min 1,169,904 / median 7,372,666 / max 20,587,587 / total 259,375,098.

23 benches; ROI instret min 2,945,848 / median 8,013,299 / max 20,587,587 / total 215,096,827.
## Micro half (2026-09-16): 10 small benches, target 100-300 K ROI instret

Same recipe and Makefile; `bb_*` = BEEBS (pristine `lib<b>.c` + pristine `support.h` in the variant dir; driver follows BEEBS's own `support/main.c`: REPEAT x { initialise_benchmark(); benchmark(); } in the ROI, `verify_benchmark()` after). Selection rationale: distinct workload types absent from the long half, distinct origins (no Mälardalen twin taken from both TACLe and BEEBS), no holdout lineage.

| Bench | Source | Sizing | ROI instret | Checksum | Notes |
|---|---|---|---:|---|---|
| tb_binarysearch | TACLe kernel/binarysearch (SNU-RT) | REPEAT 500 | 197,506 | `0x6b1d723e79fe466e` | search over a 15-entry table; _return() = search result (-1 = not found, as pristine expects) |
| tb_recursion | TACLe kernel/recursion (MRTC) | REPEAT 200 | 185,806 | `0x08322f07b4ead8b2` | recursive fib(10); checksum covers recursion_result (89) |
| tb_petrinet | TACLe sequential/petrinet (MRTC) | REPEAT 250 | 193,006 | `0x2eb09ce4c4320587` | state-machine if-chains; checksum covers the three marking arrays |
| tb_duff | TACLe test/duff (MRTC) | REPEAT 150 | 189,933 | `0xf4f4ee662a90ea34` | Duff's device copy; checksum covers duff_target[100] |
| tb_prime | TACLe kernel/prime (MRTC) | REPEAT 1500 | 216,006 | `0xaf63bd4c8601b7df` | trial division; _return() = prime_result (0 as pristine expects) |
| tb_iir | TACLe kernel/iir (DSPstone) | REPEAT 200 | 182,806 | `0x0641268fe1a2016f` | float biquads; _return() = 400 as pristine expects; checksum covers iir_wi[] float bits |
| tb_lms | TACLe kernel/lms | REPEAT 1 (native) | 154,630 | `0x46a2d96974957f19` | adaptive FIR, log/sin/sqrt from pinned libm; checksum covers lms_output[] float bits |
| bb_levenshtein | BEEBS levenshtein (M. Serrano) | REPEAT 4 | 181,093 | `0xaf63f74c86021a6d` | BEEBS convention init+benchmark in ROI; verify_benchmark()=1 (sum 122) |
| bb_whetstone | BEEBS whetstone | REPEAT 7 | 171,510 | `0xd9a12bb2f424aa43` | PRINTOUT off (shim %e formatting would be ~2/3 of the ROI); no BEEBS verification; checksum covers E1[1..4], T, T1, T2, J, K, L |
| lv_exptree | LLVM McGill/exptree | REPEAT 14 | 162,155 | `0x3b0252b705179c9c` | stdin getchar() -> shim EOF -> built-in default problem (13 32 14 -> 1412); output via shim; libc fscanf/ungetc linked via dead path, never called |

10 benches; ROI instret min 154,630 / median 184,306 / max 216,006 / total 1,834,451. All 44 pass `make check`.
