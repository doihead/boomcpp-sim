.section .init
.globl _start
_start:
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, _stack_top

    # Zero .bss so C globals start in a defined state.
    la t0, __bss_start
    la t1, __bss_end
1:
    bgeu t0, t1, 2f
    sd zero, 0(t0)
    addi t0, t0, 8
    j 1b

2:
    call __libc_init_array
    li a0, 0
    li a1, 0
    call main
    call _exit

3:
    j 3b
