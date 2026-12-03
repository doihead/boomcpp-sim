#include <stdint.h>
#include "common.h"

#define ITERS 2048

__attribute__((noinline))
double loop(double init, double a, double b) {
    double acc = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "fadd.d %0, %0, %1"
            : "+f"(acc)
            : "f"(a)
        );
        __asm__ volatile(
            "fadd.d %0, %0, %1"
            : "+f"(acc)
            : "f"(b)
        );
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    volatile double va = 0.0000001;
    volatile double vb = -0.0000001;
    double a = va;
    double b = vb;
    double init = 1.0 + (double)argc;

    ROI_BEGIN();
    double t = loop(init, a, b);
    ROI_END();
    volatile double r = t;
}
