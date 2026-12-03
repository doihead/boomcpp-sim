#include <stdint.h>
#include "common.h"

#define ITERS 1024

__attribute__((noinline))
double loop(double init) {
    double a0 = init, a1 = init + 0.1, a2 = init + 0.2, a3 = init + 0.3;
    volatile double bias0 = 1.0000001;
    volatile double bias1 = 0.9999999;
    volatile double bias2 = 1.0000003;
    volatile double bias3 = 0.9999997;
    double b0 = bias0, b1 = bias1, b2 = bias2, b3 = bias3;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "fadd.d %0, %0, %4\n\t"
            "fadd.d %1, %1, %5\n\t"
            "fadd.d %2, %2, %6\n\t"
            "fadd.d %3, %3, %7\n\t"

            "fadd.d %0, %0, %5\n\t"
            "fadd.d %1, %1, %4\n\t"
            "fadd.d %2, %2, %7\n\t"
            "fadd.d %3, %3, %6\n\t"

            "fadd.d %0, %0, %4\n\t"
            "fadd.d %1, %1, %5\n\t"
            "fadd.d %2, %2, %6\n\t"
            "fadd.d %3, %3, %7\n\t"

            "fadd.d %0, %0, %5\n\t"
            "fadd.d %1, %1, %4\n\t"
            "fadd.d %2, %2, %7\n\t"
            "fadd.d %3, %3, %6\n\t"

            "fadd.d %0, %0, %4\n\t"
            "fadd.d %1, %1, %5\n\t"
            "fadd.d %2, %2, %6\n\t"
            "fadd.d %3, %3, %7\n\t"

            "fadd.d %0, %0, %5\n\t"
            "fadd.d %1, %1, %4\n\t"
            "fadd.d %2, %2, %7\n\t"
            "fadd.d %3, %3, %6\n\t"
            : "+f"(a0), "+f"(a1), "+f"(a2), "+f"(a3)
            : "f"(b0), "f"(b1), "f"(b2), "f"(b3)
        );
    }
    return a0 + a1 + a2 + a3;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    double t = loop((double)argc);
    ROI_END();
    volatile double a = t;
}
