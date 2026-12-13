0. One-time builds

Spike (the patched tree at /home/rocky/chipyard-bmark/toolchains/riscv-tools/riscv-isa-sim). Build it with the conda compiler first on PATH; this shell's system g++ fails to link it:
cd riscv-isa-sim/build
PATH=/home/rocky/chipyard-bmark/.conda-env/bin:$PATH make -j12
bpred/build/libbimodal.so is already built. Rebuild it with make -C bpred if needed.

Surrogate:
cd simulators/megaboom
make run_soc          # or: make run_soc_swbpd (software branch predictor)

1. Workload

Use a FireMarshal nodisk image, e.g. images/firechip/br-base/br-base-bin-nodisk. Neither Spike nor the surrogate has a block device, so the root filesystem must be in the image's initramfs. Keep the ELF: Spike boots it, and the surrogate takes its tohost/fromhost addresses from it so the run can end through HTIF.
                                                                                                                                                                                       2. Take checkpoints in Spike

From the Spike directory:
LD_LIBRARY_PATH=bpred/build:build build/spike -p1 --no-time-csr --no-asid \
  --dtb=spike.dtb --branch-predictor=bimodal \
  --checkpoint=<outdir>@1500M[,3G,...] <workload ELF>
This writes <outdir>/ckpt0, <outdir>/ckpt1, … containing state.txt and mem0.bin.zst.

- Positions count retired instructions and accept k/M/G suffixes.
  - Checkpointing needs a named --branch-predictor, because the predictor is what counts instructions.
  - To place positions by the workload's length, first run once with --branch-predictor-windows=count, which reports the total.
- Both flags are required. The surrogate refuses a checkpoint unless state.txt records time_csr 0 and asid 0. BOOM has neither the time CSR nor ASIDs, and OpenSBI and Linux decide at boot
  whether to use them.
- Everything else must match what the surrogate implements, and the loader checks most of it:
  - one hart (-p1);
  - at most 16 GiB of memory at 0x80000000 (-m16384 and a spike.dtb whose memory node says the same; the restore
    program sits at 0x480000000, just above);
  - no hypervisor, vector or Sstc extensions;
  - spike.dtb, whose devices are the surrogate's: CLINT, PLIC and the SiFive UART.
- No checkpoints in M-mode. The loader refuses one taken while the hart was in M-mode (e.g. inside OpenSBI). If that happens, move the position slightly.

Optional: check a checkpoint in Spike itself with --restore=<outdir>/ckpt0 and the same flags.

3. Run it in the surrogate

build/run_soc --checkpoint <outdir>/ckpt0 --max-cycles N [--dump-counters]

- Loading: it reads the checkpoint (about 0.1 s) and restores it through the restore program, which finishes about 4,900 cycles after reset. It then applies the out-of-band fixup.
- Check on stderr: checkpoint: restored at cycle … : CSRs and integer registers match the checkpoint. If it reports mismatches, expect only BOOM's legal-value differences: medeleg bit 18,
  the mcounteren/mcountinhibit widths, the top bits of pmpaddr. Anything else is a problem.
- Output: the guest's console goes to stdout. The run ends when the workload powers off through HTIF (its exit code becomes the surrogate's) or at --max-cycles.
- Speed: about 260–430k cycles/s.

4. Validate against Spike (recommended for each new checkpoint)

Get a commit log from each simulator:
build/run_soc ... --commit-log surrogate.txt 200000
LD_LIBRARY_PATH=bpred/build:build build/spike <same flags as step 2> \
  --restore=<outdir>/ckpt0 --log-commits --log=/dev/stderr <ELF> 2>&1 >/dev/null \
  | grep -a '^core' | head -n 200100 > spike.txt
Then compare pc and instruction, allowing for the expected differences:
- sret/mret privilege is reported after the instruction in the surrogate's trace, before it in Spike's.
- ecall lines appear only in the surrogate's log.
- Extra LR/SC loop iterations appear in the surrogate, because its store-conditional can fail.
- 42 extra OpenSBI instructions per emulated rdtime appear in the surrogate, because BOOM leaves mtval as 0.

Real divergences only start at timer interrupts, which arrive at different instruction counts.

Gap: the comparison script exists only in my scratchpad. It should become a repo tool, for example tools/compare_commits.py.

5. Measuring a window

Caches, TLBs and the branch predictor start cold, so warm up before measuring. The harness reads roi.txt from the checkpoint directory. Its format is <start pc in hex> <warmup insts>
<measured insts>, and the start pc should be the checkpoint's pc (decimal in state.txt):
printf '%x 50000000 100000000\n' $(awk '/^pc /{print $2; exit}' <outdir>/ckpt0/state.txt) > <outdir>/ckpt0/roi.txt
Counting starts at the first retirement of that pc, which excludes the restore program. The run ends after warmup + measured instructions.

Gap: --dump-counters prints totals since reset, so warmup is included. Today, per-window numbers need two runs and a subtraction. A counter snapshot at the warmup boundary would fix that.

6. The same checkpoint on the RTL (memory size aside)

- --checkpoint-export FILE writes a self-restoring ELF, for Chipyard's make run-binary LOADMEM=1 BINARY=FILE.
- --checkpoint-no-fixup makes the surrogate behave as the RTL will. A no-fixup run and a run of the exported ELF matched cycle for cycle over 3M cycles.