#!/bin/bash
# Bare-metal SoC tests (tests/soc/*.S): assemble each with the RISC-V GNU toolchain, run it on build/run_soc and check
# that it exits with code 0 (uart.S must also print its line).  Usage: tests/soc/run.sh [run_soc binary]
# RISCV_PREFIX selects the toolchain (default riscv64-unknown-elf-).
set -u
here=$(cd "$(dirname "$0")" && pwd)
sim=${1:-$here/../../build/run_soc}
cc=${RISCV_PREFIX:-riscv64-unknown-elf-}gcc
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
fail=0
for src in "$here"/*.S; do
  t=$(basename "$src" .S)
  if ! "$cc" -nostdlib -nostartfiles -march=rv64imac_zicsr -mabi=lp64 -Wl,--no-warn-rwx-segments -I"$here" \
       -T "$here/link.ld" "$src" -o "$out/$t.riscv"; then echo "FAIL $t (build)"; fail=1; continue; fi
  log=$("$sim" --elf "$out/$t.riscv" --max-cycles 3000000 2>&1)
  ok=0; grep -q 'program finished exit=0$' <<<"$log" && ok=1
  [ "$t" = uart ] && ! grep -q '^Hello, UART!$' <<<"$log" && ok=0
  if [ $ok = 1 ]; then echo "ok   $t"; else echo "FAIL $t: $(grep 'run:' <<<"$log" | tail -1)"; fail=1; fi
done
exit $fail
