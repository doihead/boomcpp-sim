#include <stdint.h>
#include "common.h"

/*
 * FP physical register file pressure benchmark.
 * 16 independent FP accumulator chains, each performing fadd.d per iteration.
 * All 16 values are live simultaneously, requiring 16 architectural + rename
 * registers. With BOOM's 64 FP phys regs and ROB=64, rename stalls occur
 * when the free list is exhausted. gem5 has 128 FP phys regs → more headroom.
 */

#define ITERS 2048

__attribute__((noinline))
double loop(double init) {
    double a0  = init + 0.001;
    double a1  = init + 0.002;
    double a2  = init + 0.003;
    double a3  = init + 0.004;
    double a4  = init + 0.005;
    double a5  = init + 0.006;
    double a6  = init + 0.007;
    double a7  = init + 0.008;
    double a8  = init + 0.009;
    double a9  = init + 0.010;
    double a10 = init + 0.011;
    double a11 = init + 0.012;
    double a12 = init + 0.013;
    double a13 = init + 0.014;
    double a14 = init + 0.015;
    double a15 = init + 0.016;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a0)  : "f"(a1));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a1)  : "f"(a2));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a2)  : "f"(a3));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a3)  : "f"(a4));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a4)  : "f"(a5));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a5)  : "f"(a6));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a6)  : "f"(a7));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a7)  : "f"(a8));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a8)  : "f"(a9));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a9)  : "f"(a10));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a10) : "f"(a11));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a11) : "f"(a12));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a12) : "f"(a13));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a13) : "f"(a14));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a14) : "f"(a15));
        __asm__ volatile("fadd.d %0, %0, %1" : "+f"(a15) : "f"(a0));
    }

    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7
         + a8 + a9 + a10 + a11 + a12 + a13 + a14 + a15;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    volatile double vinit = 1.0;
    double init = vinit + (double)argc;

    ROI_BEGIN();
    double t = loop(init);
    ROI_END();
    volatile double r = t;
}
