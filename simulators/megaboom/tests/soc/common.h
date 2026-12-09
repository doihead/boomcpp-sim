// Shared by the bare-metal SoC tests: HTIF exit through tohost (the harness's TSI host polls it).
// Exit code 0 = pass; a test's other codes are listed at its top.
#define EXIT(c) li a0, ((c) << 1) | 1; j exit

#define EXIT_ROUTINE \
exit:                      \
  la   t0, tohost;         \
  sd   a0, 0(t0);          \
1:j    1b;                 \
  .section .tohost, "aw", @progbits; \
  .align 6;                \
  .globl tohost;           \
tohost: .dword 0;          \
  .align 6;                \
  .globl fromhost;         \
fromhost: .dword 0
