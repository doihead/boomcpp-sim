# Polybench (LLVM test-suite copy): SMALL dataset; dump arrays (into the
# checksum) so the kernel is live; FP contraction off as the upstream CMake does.
lv_gemm_CFLAGS := -DSMALL_DATASET -DPOLYBENCH_DUMP_ARRAYS -DFP_ABSTOLERANCE=1e-5 -DFMA_DISABLED=1 -ffp-contract=off
