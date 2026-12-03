#include <stdint.h>
#include "common.h"

#define ITERS 2048

__attribute__((noinline))
uint64_t loop(uint64_t seed) {
    volatile uint64_t vdiv = 3;
    uint64_t d = vdiv;
    uint64_t val = seed | (1ULL << 62);
    uint64_t lfsr = 0xACE1ACE1ACE1ULL;
    int i;

    for (i = 0; i < ITERS; i++) {
        val = val / d;
        lfsr ^= lfsr << 13;
        lfsr ^= lfsr >> 7;
        lfsr ^= lfsr << 17;
        val = val ^ lfsr;
        val = val | (1ULL << 62);
    }
    return val;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
