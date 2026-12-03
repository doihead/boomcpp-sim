# Performance counters from software (TMA MMIO device + HPM CSRs)

The C++ model carries the RTL's BoomPerfCounterDevice (TileLink MMIO at 0x10030000 + 0x1000 * tile): a control word at
offset 0 (bit 0 snapshot, bit 1 release, bit 2 live-minus-snapshot) and 110 read-only 64-bit counters from offset 8
(cycles, instret, the TMA level-1/2 metrics, retired-instruction classes, stall/full cycles, cache/TLB misses, branch
breakdowns, memory-ordering and L2 counters).  The 16 HPM counters live in the CSR model (mhpmcounter3.., mhpmevent3..).
All of them are core/tile ports compared by the lockstep check, so they are bit-exact.

`tma_dump_demo.c` programs two HPM events, times a load/store loop between a snapshot and release, prints the CSR deltas,
then snapshots again and prints all 110 MMIO counters by name (tma_dump_all from chipyard/tests/tmatests/tma_counters.h).
Console output reaches the host through the harness's HTIF write syscall (modules/harness/serial.hh, 2026-10-11).

Build (Chipyard riscv-tools, HTIF newlib):
    R=$CHIPYARD/.conda-env/riscv-tools; T=$CHIPYARD/tests
    $R/bin/riscv64-unknown-elf-gcc -march=rv64gc -mabi=lp64d -mcmodel=medany -O2 -static -specs=htif_nano.specs \
        -T $T/htif.ld -I $T/tmatests tma_dump_demo.c -o tma_dump_demo.riscv
Run:
    ./build/run_soc --elf tma_dump_demo.riscv --max-cycles 30000000

## Dumping without changing the program
`run_soc --dump-counters` (or the RTL's spelling `+dump-tma-counters`, or env BOOMCPP_DUMP_COUNTERS=1) prints the 110 device
counters at the end of the run in SimTMACounterDump's format (`  %-32s = %20lu`, same names and order, so the two dumps diff
directly), followed by mcycle, minstret and every programmed HPM counter with its event selector.  Writing bit 2 of the
device's control word from software prints live-minus-snapshot in the Chisel printf format, as the RTL does (test_dump.c).
tools/perf/tma_counter_names.inc is generated from the RTL's SimTMACounterDump.cc.
