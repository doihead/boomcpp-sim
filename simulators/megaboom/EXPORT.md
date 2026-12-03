# Exported speed-lineage entry

configuration mega, iteration 78, entry f36c584933af, created 2026-10-11T03:50:23
timed mean 183,785 cyc/s on the loop's evaluation nodes; parent 6ba86418aeee

## Build
    make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check
(zstd missing? ZSTD_DIR=$(bash harness/ensure_zstd.sh | tail -1); check binary for lockstep: add check_bin)

## Run
    ./build/run_soc --elf prog.riscv --max-cycles 50000000            # standalone, HTIF console on stdout
    ./build/run_soc --elf prog.riscv --max-cycles N --dump-counters   # + the 110 TMA counters and HPM CSRs at exit
    ./build/eval_merged_check --bench-dir <trace dir> --check-all      # lockstep against an RTL trace, every module compared

## Notes of this entry
graft onto 6ba86418aeee: modules/tile/model.hh, tools/perf/tma_counter_names.inc, tools/run_soc_main.cc
counter dump: run_soc --dump-counters / +dump-tma-counters prints the 110 BoomPerfCounterDevice counters at exit in SimTMACounterDump's format plus the HPM CSRs; the device's control bit 2 (dump live-minus-snapshot) prints like the RTL's SynthesizePrintf; names table tools/perf/tma_counter_names.inc. Output-only; head build + CF1 lockstep MATCH
ADOPTED at the parent's speed (183,785); this graft measured 182,936 cyc/s (within tolerance 0.95); the next turn re-measures.
[2026-10-15 UART fix, applied in place to the stored source] uartClockDomainWrapper.uart_0: transmit bit period div+1 (reload prescaler with div) and receive start on debounce == 3, as UARTTx.sv / UARTRx.sv.  Found by the Mega cosim campaign (xalancbmk Linux console output); no training program used the UART, so scores are unaffected.
