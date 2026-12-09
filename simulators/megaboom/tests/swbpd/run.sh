#!/bin/bash
# Lockstep unit test of fe::SwBPD against a Verilator build of the SwBPDMegaBoomV3Config BranchPredictor (tb.cc).
# usage: tests/swbpd/run.sh [cycles] [seed]
#   SWBPD_RTL  the config's gen-collateral directory (BranchPredictor.sv, the bank / harness sources, *_sw.cc)
#   VERILATOR  verilator binary (default: verilator on PATH)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
RTL=${SWBPD_RTL:?set SWBPD_RTL to the SwBPDMegaBoomV3Config gen-collateral directory}
VERILATOR=${VERILATOR:-verilator}
W=$root/build/swbpd_tb
rm -rf "$W"; mkdir -p "$W"
# the repository's copies of the C predictor are the RTL's, byte for byte
cmp "$RTL/btb_sw.cc" "$root/modules/tile.frontend.swbpd/btb_sw.cc"
cmp "$RTL/predictor_sw.cc" "$root/modules/tile.frontend.swbpd/predictor_sw.cc"
# the Verilator side gets its own copy of the C tables: every symbol of the two files renamed
REN=""
for s in initialize_branch_predictor predict_branch update_branch bimodal_table initialize_btb predict_target update_btb \
         btb_addrs btb_targs btb_is_br btb_is_jal entry_point; do REN="$REN -D$s=vl_$s"; done
"$VERILATOR" --cc --build -j 8 -Wno-fatal -Wno-lint -Wno-style --top-module BranchPredictor -CFLAGS "-O2 $REN" -Mdir "$W/obj" \
    "$RTL/BranchPredictor.sv" "$RTL/ComposedBranchPredictorBank.sv" "$RTL/SwBranchPredictorBank.sv" \
    "$RTL/predictor_harness.v" "$RTL/btb_harness.v" > "$W/verilator.log" 2>&1 || { tail -20 "$W/verilator.log"; exit 1; }
for f in btb_sw predictor_sw; do g++ -O2 -w $REN -c "$RTL/$f.cc" -o "$W/vl_$f.o"; done
read -r BTB_ORDER PRED_ORDER < <(python3 "$here/dpi_order.py" "$W/obj")
echo "standalone build call order: btb $BTB_ORDER  pred $PRED_ORDER"
VROOT=$("$VERILATOR" --getenv VERILATOR_ROOT)
g++ -std=c++20 -O2 -march=native -w -DBOOMCPP_SWBPD "-DSWBPD_BTB_ORDER=$BTB_ORDER" "-DSWBPD_PRED_ORDER=$PRED_ORDER" \
    -I"$root" -I"$W/obj" -I"$VROOT/include" -I"$VROOT/include/vltstd" "$here/tb.cc" \
    "$root/modules/tile.frontend.swbpd/btb_sw.cc" "$root/modules/tile.frontend.swbpd/predictor_sw.cc" \
    "$W/vl_btb_sw.o" "$W/vl_predictor_sw.o" "$W/obj/VBranchPredictor__ALL.a" "$W/obj/libverilated.a" -lpthread -o "$W/tb"
"$W/tb" "${1:-2000000}" "${2:-1}"
