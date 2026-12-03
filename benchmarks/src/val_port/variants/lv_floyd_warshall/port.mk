# Polybench (LLVM test-suite copy): MINI dataset; dump arrays (into the
# checksum) so the kernel is live; FP contraction off as the upstream CMake does.
lv_floyd_warshall_CFLAGS := -DMINI_DATASET -DPOLYBENCH_DUMP_ARRAYS -DFP_ABSTOLERANCE=1e-5 -DFMA_DISABLED=1 -ffp-contract=off
