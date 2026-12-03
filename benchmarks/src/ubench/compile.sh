#!/usr/bin/env bash
# ============================================================
# compile.sh — Build the ubench microbenchmarks (.gem5.elf + .verilator.riscv).
#
# Usage:
#   ./compile.sh        # build both images for every benchmark
#
# Outputs (see ubench/Makefile for details):
#   build/<name>.gem5.elf        + .dump
#   build/<name>.verilator.riscv + .dump
#
# Self-contained: needs only the riscv64-unknown-elf- toolchain on PATH
# (conda env create -f ../env.yml && conda activate benchmarks-build).  gem5's
# m5 ops are vendored (m5op.S + gem5/), so no gem5 checkout is required.
# ============================================================
set -euo pipefail

cd "$(dirname "$0")"

JOBS="${JOBS:-8}"

if ! command -v riscv64-unknown-elf-gcc >/dev/null 2>&1; then
    echo "error: riscv64-unknown-elf-gcc not on PATH" >&2
    echo "       conda env create -f ../env.yml && conda activate benchmarks-build" >&2
    exit 1
fi

make all -j"$JOBS"

echo "done."
