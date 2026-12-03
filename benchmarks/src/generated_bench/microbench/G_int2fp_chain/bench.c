#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t ival = init | 1;
    volatile double v_bias = 0.5;
    double bias = v_bias;
    double fval;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "fcvt.d.lu %[f], %[iv]\n\t"
            "fadd.d    %[f], %[f], %[b]\n\t"
            "fcvt.lu.d %[iv], %[f], rtz\n\t"
            : [f] "=&f"(fval), [iv] "+r"(ival)
            : [b] "f"(bias)
        );
        ival = (ival & 0xFFFFFFFF) | 1;

        __asm__ volatile(
            "fcvt.d.lu %[f], %[iv]\n\t"
            "fadd.d    %[f], %[f], %[b]\n\t"
            "fcvt.lu.d %[iv], %[f], rtz\n\t"
            : [f] "=&f"(fval), [iv] "+r"(ival)
            : [b] "f"(bias)
        );
        ival = (ival & 0xFFFFFFFF) | 1;
    }
    return ival;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
