#include <stdint.h>
#include "common.h"

#define ITERS 2048

static inline double do_fsqrt(double x) {
    double result;
    __asm__ volatile("fsqrt.d %0, %1" : "=f"(result) : "f"(x));
    return result;
}

__attribute__((noinline))
double loop(double seed) {
    volatile double vbias = 1.5;
    double bias = vbias;
    double x = seed + 4.0;
    int i;

    for (i = 0; i < ITERS; i++) {
        x = do_fsqrt(x);
        x = x + bias;
    }
    return x;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    double t = loop((double)argc);
    ROI_END();
    volatile double a = t;
}
