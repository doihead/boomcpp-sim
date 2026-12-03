# Exported speed-lineage entry

configuration medium_v2, iteration 0, entry 9db961e1f303, created 2026-10-12T05:15:31
timed mean 243,365 cyc/s on the loop's evaluation nodes; parent None

## Build
    make -j16 PY=python3 ZSTD_DIR=system ports_all run_soc portable_check
(zstd missing? ZSTD_DIR=$(bash harness/ensure_zstd.sh | tail -1); check binary for lockstep: add check_bin)

## Run
    ./build/run_soc --elf prog.riscv --max-cycles 50000000            # standalone, HTIF console on stdout
    ./build/run_soc --elf prog.riscv --max-cycles N --dump-counters   # + the 110 TMA counters and HPM CSRs at exit
    ./build/eval_merged_check --bench-dir <trace dir> --check-all      # lockstep against an RTL trace, every module compared

## Notes of this entry
seed: the frozen medium_v2 module models on the overlay tree the exported MegaBOOM tree (simulators/megaboom).
[2026-10-15 UART fix, applied in place to the stored source] uartClockDomainWrapper.uart_0: transmit bit period div+1 (reload prescaler with div) and receive start on debounce == 3, as UARTTx.sv / UARTRx.sv.  Found by the Mega cosim campaign (xalancbmk Linux console output); no training program used the UART, so scores are unaffected.
