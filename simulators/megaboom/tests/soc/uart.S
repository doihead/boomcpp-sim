// SiFive UART transmit: writes "Hello, UART!\n" through txdata (the simulator prints each byte the transmitter takes
// from its queue), then waits for ip.txwm with txcnt = 1, i.e. for the queue to drain.  Pass: exit 0 and the line on stdout.
#include "common.h"
  .section .text.init
  .globl _start
_start:
  li   t0, 0x10020000        # UART base
  li   t1, 1
  sw   t1, 0x08(t0)          # txctrl: txen = 1, txcnt = 0
  la   a0, msg
1:lbu  t2, 0(a0)
  beqz t2, 3f
2:lw   t3, 0x00(t0)          # txdata: bit 31 = full
  bltz t3, 2b
  sw   t2, 0x00(t0)
  addi a0, a0, 1
  j    1b
3:li   t1, 0x10001           # txctrl: txen = 1, txcnt = 1 -> ip.txwm while the queue is empty
  sw   t1, 0x08(t0)
4:lw   t3, 0x14(t0)          # ip
  andi t3, t3, 1
  beqz t3, 4b
  li   a0, 1
EXIT_ROUTINE
  .section .rodata
msg: .asciz "Hello, UART!\n"
