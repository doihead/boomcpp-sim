// Instruction fetch from the error device: the I$ refill must complete instead of stalling the frontend (the Linux
// boot hang: a wrong-path fetch to 0x3cb4).  The BOOM I$ ignores denied, so the fetched zeros raise an illegal
// instruction (mcause 2).  exit codes: 0 pass, 2 no trap, 3 other mcause
#include "common.h"
  .section .text.init
  .globl _start
_start:
  la   t0, trap
  csrw mtvec, t0
  li   t1, 0x3000
  jalr x0, 0(t1)
  EXIT(2)
  .align 2
trap:
  csrr t1, mcause
  li   t2, 2
  beq  t1, t2, 1f
  EXIT(3)
1:li   a0, 1
  j    exit
EXIT_ROUTINE
