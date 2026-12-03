#include <stdint.h>
#include "common.h"

#define ITERS 1024

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    volatile uint64_t vmul = 5;
    uint64_t m = vmul;

    volatile double fa_v = 1.0000001;
    volatile double fb_v = 0.9999999;
    double fa = fa_v, fb = fb_v;

    volatile uint64_t idata = 0x12345678;
    uint64_t ld_val = idata;

    int i;

    for (i = 0; i < ITERS; i++) {
        uint64_t m0, m1, m2, m3, m4, m5;
        __asm__ volatile(
            "mul %0, %6, %7\n\t"
            "mul %1, %0, %7\n\t"
            "mul %2, %1, %7\n\t"
            "mul %3, %2, %7\n\t"
            "mul %4, %3, %7\n\t"
            "mul %5, %4, %7\n\t"
            : "=r"(m0),"=r"(m1),"=r"(m2),"=r"(m3),"=r"(m4),"=r"(m5)
            : "r"(acc), "r"(m)
        );

        uint64_t a0,a1,a2,a3,a4,a5,a6,a7;
        __asm__ volatile(
            "addi %0, %8, 1\n\t"
            "addi %1, %8, 2\n\t"
            "addi %2, %8, 3\n\t"
            "addi %3, %8, 4\n\t"
            "xori %4, %8, 5\n\t"
            "xori %5, %8, 6\n\t"
            "xori %6, %8, 7\n\t"
            "xori %7, %8, 8\n\t"
            : "=r"(a0),"=r"(a1),"=r"(a2),"=r"(a3),
              "=r"(a4),"=r"(a5),"=r"(a6),"=r"(a7)
            : "r"(ld_val)
        );

        double f0,f1,f2,f3,f4,f5,f6,f7;
        __asm__ volatile(
            "fadd.d %0, %8, %9\n\t"
            "fadd.d %1, %0, %9\n\t"
            "fadd.d %2, %1, %8\n\t"
            "fadd.d %3, %2, %8\n\t"
            "fadd.d %4, %3, %9\n\t"
            "fadd.d %5, %4, %9\n\t"
            "fadd.d %6, %5, %8\n\t"
            "fadd.d %7, %6, %8\n\t"
            : "=f"(f0),"=f"(f1),"=f"(f2),"=f"(f3),
              "=f"(f4),"=f"(f5),"=f"(f6),"=f"(f7)
            : "f"(fa), "f"(fb)
        );

        double g0,g1,g2,g3,g4,g5,g6,g7;
        __asm__ volatile(
            "fmul.d %0, %8, %9\n\t"
            "fmul.d %1, %0, %9\n\t"
            "fmul.d %2, %1, %8\n\t"
            "fmul.d %3, %2, %8\n\t"
            "fmul.d %4, %3, %9\n\t"
            "fmul.d %5, %4, %9\n\t"
            "fmul.d %6, %5, %8\n\t"
            "fmul.d %7, %6, %8\n\t"
            : "=f"(g0),"=f"(g1),"=f"(g2),"=f"(g3),
              "=f"(g4),"=f"(g5),"=f"(g6),"=f"(g7)
            : "f"(fa), "f"(fb)
        );

        double fsum;
        __asm__ volatile(
            "fadd.d %0, %1, %2\n\t"
            "fadd.d %0, %0, %3\n\t"
            : "=f"(fsum)
            : "f"(f7), "f"(g7), "f"(fa)
        );

        uint64_t fint;
        __asm__ volatile("fcvt.lu.d %0, %1, rtz" : "=r"(fint) : "f"(fsum));

        acc = (m5 ^ a0) + (a1 ^ a2) + (a3 ^ a4) + (a5 ^ a6) + a7 + fint;
    }

    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
    (void)r;
}
