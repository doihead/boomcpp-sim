// UART txwm -> PLIC source 1 -> context 0 (M) -> mip.MEIP -> trap; claim / complete.
// exit codes: 0 ok, 2 pending never set, 3 MEIP while threshold masks it, 4 no trap, 5 bad mcause,
//             6 bad claim id, 7 pending after claim, 8 interrupt again after complete
#include "common.h"
  .section .text.init
  .globl _start
_start:
  la   t0, handler
  csrw mtvec, t0
  li   s0, 0x0c000000          # PLIC
  li   s1, 0x10020000          # UART
  li   t1, 1
  sw   t1, 4(s0)               # priority[1] = 1
  li   t1, 2
  li   t2, 0x0c002000
  sw   t1, 0(t2)               # enable ctx0, source 1
  li   s2, 0x0c200000          # ctx0 threshold / claim
  li   t1, 1
  sw   t1, 0(s2)               # threshold = 1: masked
  li   t1, 0x10001
  sw   t1, 0x08(s1)            # txctrl: txen, txcnt = 1 (queue empty -> txwm)
  li   t1, 1
  sw   t1, 0x10(s1)            # ie.txwm
  li   t1, 0x800
  csrw mie, t1                 # MEIE
  li   t3, 1000
1:addi t3, t3, -1
  bnez t3, 1b
  li   t2, 0x0c001000
  lw   t1, 0(t2)
  andi t1, t1, 2
  bnez t1, 2f
  EXIT(2)
2:csrr t1, mip
  srli t1, t1, 11
  andi t1, t1, 1
  beqz t1, 3f
  EXIT(3)
3:csrsi mstatus, 8             # MIE
  sw   zero, 0(s2)             # threshold = 0: interrupt
  li   t3, 100000
4:addi t3, t3, -1
  bnez t3, 4b
  EXIT(4)
handler:
  csrr t1, mcause
  li   t2, 0x800000000000000b
  beq  t1, t2, 5f
  EXIT(5)
5:lw   s3, 4(s2)               # claim
  li   t2, 1
  beq  s3, t2, 6f
  EXIT(6)
6:li   t2, 0x0c001000
  lw   t1, 0(t2)
  beqz t1, 7f
  EXIT(7)
7:sw   zero, 0x10(s1)          # ie = 0: line drops
  sw   s3, 4(s2)               # complete
  li   t3, 1000
8:addi t3, t3, -1
  bnez t3, 8b
  csrr t1, mip
  srli t1, t1, 11
  andi t1, t1, 1
  beqz t1, 9f
  EXIT(8)
9:li   a0, 1
EXIT_ROUTINE
