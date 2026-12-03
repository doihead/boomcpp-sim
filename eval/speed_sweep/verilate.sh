#!/bin/bash
# Build the Verilator baseline of the speed sweep: the Chipyard RTL simulator of a Ckpt*BoomV3HumanCommitLogTMAConfig,
# Verilated as Chipyard's sims/verilator Makefile does, with two changes:
#   - zero power-on state (--x-assign 0 --x-initial 0, RANDOM=0), as in the golden-trace build, so its cycle counts
#     equal the RTL counts in benchmarks/manifest.json;
#   - -march=native in the C++ flags;
#   - TestDriver.v prints "*** PASSED *** Completed after N simulation cycles" without +verbose (which would also turn
#     on the commit log), so run_sweep.py can read the cycle count. The patched copy lives in OUTDIR.
# Run inside Chipyard's environment (source <chipyard>/env.sh, which sets $RISCV), after elaborating the config:
#   cd <chipyard>/sims/verilator && make verilog CONFIG=CkptMegaBoomV3HumanCommitLogTMAConfig
#   eval/speed_sweep/verilate.sh <chipyard> CkptMegaBoomV3HumanCommitLogTMAConfig THREADS OUTDIR
set -euo pipefail
CY=$(realpath "$1"); CFG=$2; T=$3; OUT=$4
GEN=$CY/sims/verilator/generated-src/chipyard.harness.TestHarness.$CFG; G=$GEN/gen-collateral
DRAM=$CY/tools/DRAMSim2
[ -f "$GEN/sim_files.common.f" ] || { echo "no $GEN/sim_files.common.f: run 'make verilog CONFIG=$CFG' in $CY/sims/verilator first"; exit 1; }
[ -f "$DRAM/libdramsim.so" ] || make -C "$DRAM" libdramsim.so
rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(realpath "$OUT")
perl -0pe 's/if \(verbose\)(\s*\n\s*\$fdisplay\(stderr, "\*\*\* PASSED)/if (1)   \/\/ speed sweep: report the cycle count without +verbose$1/' "$G/TestDriver.v" > "$OUT/TestDriver.v"
grep -q "speed sweep: report" "$OUT/TestDriver.v" || { echo "could not patch $G/TestDriver.v"; exit 1; }
sed "s#^$G/TestDriver.v\$#$OUT/TestDriver.v#" "$GEN/sim_files.common.f" > "$OUT/sim_files.f"
grep -q "^$OUT/TestDriver.v$" "$OUT/sim_files.f" || { echo "TestDriver.v not found in $GEN/sim_files.common.f"; exit 1; }
verilator --main --timing --cc --exe \
  -CFLAGS " -O3 -std=c++17 -I$RISCV/include -I$DRAM -I$G -march=native -DVERILATOR" \
  -LDFLAGS " -L$RISCV/lib -Wl,-rpath,$RISCV/lib -L$DRAM -Wl,-rpath,$DRAM -lriscv -lfesvr -ldramsim " \
  --threads "$T" --threads-dpi all -O3 --x-assign 0 --x-initial 0 --output-split 10000 --output-split-cfuncs 100 --assert \
  -Wno-fatal --timescale 1ns/1ps --max-num-width 1048576 \
  +define+CLOCK_PERIOD=1.0 +define+RESET_DELAY=777.7 +define+PRINTF_COND=TestDriver.printf_cond +define+STOP_COND=!TestDriver.reset \
  +define+MODEL=TestHarness +define+RANDOMIZE_MEM_INIT +define+RANDOMIZE_REG_INIT +define+RANDOMIZE_GARBAGE_ASSIGN +define+RANDOMIZE_INVALID_ASSIGN \
  "+define+RANDOM=32'h0" +define+VERILATOR --top-module TestDriver --vpi +incdir+$G \
  -f "$OUT/sim_files.f" -o "$OUT/simulator" -Mdir "$OUT"
make -C "$OUT" -f VTestDriver.mk -j"$(nproc)" OPT_FAST=-O3
echo "$OUT/simulator"
