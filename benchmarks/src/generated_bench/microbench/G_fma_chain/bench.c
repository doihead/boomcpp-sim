#include <stdint.h>
#include "common.h"

#define ITERS 2048

__attribute__((noinline))
double loop(double init, double a, double b) {
    double acc = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "fmadd.d %0, %0, %1, %2"
            : "+f"(acc)
            : "f"(a), "f"(b)
        );
        __asm__ volatile(
            "fmadd.d %0, %0, %1, %2"
            : "+f"(acc)
            : "f"(b), "f"(a)
        );
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    volatile double va = 1.0000001;
    volatile double vb = 0.9999999;
    double a = va;
    double b = vb;
    double init = 1.0 + (double)argc;

    ROI_BEGIN();
    double t = loop(init, a, b);
    ROI_END();
    volatile double r = t;
}
