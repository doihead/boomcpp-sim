#include <stdint.h>
#include "common.h"

#define ITERS 2048

__attribute__((noinline))
double loop(double seed) {
    volatile double va = 1.4142135623730951;
    volatile double vb = 0.7071067811865476;
    double a = va;
    double b = vb;
    double x = seed + 1.0;
    int i;

    for (i = 0; i < ITERS; i += 2) {
        x = x / a;
        x = x / b;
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
