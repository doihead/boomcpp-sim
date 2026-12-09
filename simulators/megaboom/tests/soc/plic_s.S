// context 1 (S): uart txwm -> mip.SEIP; claim via 0xc201004.  exit 0 ok, 2 no SEIP, 3 MEIP set, 4 bad claim, 5 SEIP after complete
#include "common.h"
  .section .text.init
  .globl _start
_start:
  li   s0, 0x0c000000
  li   s1, 0x10020000
  li   t1, 1
  sw   t1, 4(s0)
  li   t1, 2
  li   t2, 0x0c002080
  sw   t1, 0(t2)              # enable ctx1 only
  li   s2, 0x0c201000
  sw   zero, 0(s2)
  li   t1, 0x10001
  sw   t1, 0x08(s1)
  li   t1, 1
  sw   t1, 0x10(s1)
  li   t3, 1000
1:addi t3, t3, -1
  bnez t3, 1b
  csrr t1, mip
  srli t2, t1, 9
  andi t2, t2, 1
  bnez t2, 2f
  EXIT(2)
2:srli t2, t1, 11
  andi t2, t2, 1
  beqz t2, 3f
  EXIT(3)
3:lw   s3, 4(s2)
  li   t2, 1
  beq  s3, t2, 4f
  EXIT(4)
4:sw   zero, 0x10(s1)
  sw   s3, 4(s2)
  li   t3, 1000
5:addi t3, t3, -1
  bnez t3, 5b
  csrr t1, mip
  srli t2, t1, 9
  andi t2, t2, 1
  beqz t2, 6f
  EXIT(5)
6:li   a0, 1
EXIT_ROUTINE
