# Provenance

Vendored 2026-08-20 from https://github.com/eembc/coremark-pro.git
@ 4832cc67b0926c7a80a4b7ce0ce00f4640ea6bec (`.git` stripped).

Carries exactly the three sanctioned adaptation-layer edits (the AL —
`mith/al/` — is the ONLY surface EEMBC app note CMP01 permits modifying;
`mith/src/` and `benchmarks/` are pristine):

1. `mith/al/include/th_cfg.h` — the `#error` for `!HAVE_FILEIO` commented
   out (per the app note; real stdio.h FILE clashes with EE_FILE otherwise).
2. `mith/al/src/th_al.c` — `CMP_RDCYCLE_TICKS` timing branch (GETMYTIME via
   `csrr mcycle` on riscv).
3. `mith/al/src/th_al.c` — `CMP_HOLDOUT_ROI`: ROI_BEGIN/ROI_END from the
   ubench `common.h` bracketing al_signal_start/al_signal_finished (the MITH
   timed section: init + bench + verify, exactly once per verification run).

This flow's holdout builds (`cmp_port/`) compile the nine
workloads against this tree; downscaled dataset variants live there, not here.

DO NOT rebuild + reinstall holdout binaries casually: goldens exist for the
installed images, and layout shifts change cycle counts (rebuild only a bench
whose golden is being regenerated).

## boomcpp copy

This copy keeps only the files the 8 CoreMark-PRO ports in `../cmp_port` read when they are built (the MITH
harness, the adaptation layer and the kernels and data of the 8 workloads) plus LICENSE.md, README.md and this
file.  The other upstream files are removed; nothing that remains was modified beyond the adaptation-layer edits
described above.  The full tree is at https://github.com/eembc/coremark-pro.
