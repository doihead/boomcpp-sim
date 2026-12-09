// Load from the error device (0x3000-0x3fff): the access must complete instead of hanging the core.  The device answers
// with a denied AccessAckData, which the BOOM D$ does not turn into an access fault, so the load returns zero.
// exit codes: 0 pass, 2 trap taken (a0 holds mcause in s1), 3 loaded value nonzero
#include "common.h"
  .section .text.init
  .globl _start
_start:
  la   t0, trap
  csrw mtvec, t0
  li   t1, 0x3000
  li   t2, -1
  ld   t2, 0(t1)
  beqz t2, 1f
  EXIT(3)
1:li   a0, 1
  j    exit
  .align 2
trap:
  csrr s1, mcause
  EXIT(2)
EXIT_ROUTINE
