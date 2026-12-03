#include <stdint.h>
#include "common.h"

/*
 * ROB capacity pressure benchmark.
 * Interleaves long-latency integer multiply chains with independent ALU ops.
 * The multiply chain (6-cycle latency per mul in gem5) occupies the ROB head,
 * while 30 independent adds behind it fill remaining ROB entries.
 * BOOM ROB=64 fills and stalls dispatch much sooner than gem5 ROB=128.
 */

#define ITERS 1024

__attribute__((noinline))
uint64_t loop(uint64_t seed) {
    uint64_t m = seed;
    uint64_t a0 = 1, a1 = 2, a2 = 3, a3 = 4;
    uint64_t a4 = 5, a5 = 6, a6 = 7, a7 = 8;
    uint64_t a8 = 9, a9 = 10, a10 = 11, a11 = 12;
    uint64_t a12 = 13, a13 = 14;
    int i;

    for (i = 0; i < ITERS; i++) {
        /* Multiply chain — serialized, occupies ROB head for many cycles */
        __asm__ volatile(
            "mul %0, %0, %1"
            : "+r"(m)
            : "r"(seed)
        );
        __asm__ volatile(
            "mul %0, %0, %1"
            : "+r"(m)
            : "r"(seed)
        );

        /* 14 independent add chains — fill ROB entries behind the mul chain */
        a0 += m; a1 += m; a2 += m; a3 += m;
        a4 += m; a5 += m; a6 += m; a7 += m;
        a8 += m; a9 += m; a10 += m; a11 += m;
        a12 += m; a13 += m;
    }

    return m + a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7
             + a8 + a9 + a10 + a11 + a12 + a13;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    volatile uint64_t vs = 3;
    uint64_t seed = vs + (uint64_t)argc;

    ROI_BEGIN();
    uint64_t t = loop(seed);
    ROI_END();
    volatile uint64_t r = t;
}
