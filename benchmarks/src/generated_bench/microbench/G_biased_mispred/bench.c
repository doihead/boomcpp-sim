#include <stdint.h>
#include "common.h"

#define ITERS 8192

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    unsigned lfsr = 0xACE1u;
    int i;

    for (i = 0; i < ITERS; i++) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);

        /* Branch 1: taken ~6.25% of the time (bit 3 AND bit 0 AND bit 1 AND bit 2) */
        if ((lfsr & 0xF) == 0) {
            acc += (uint64_t)lfsr << 1;
            acc ^= acc >> 3;
        } else {
            acc += 1;
        }

        /* Branch 2: taken ~3.1% (5-bit zero) */
        if ((lfsr & 0x1F) == 0) {
            acc -= (uint64_t)lfsr;
            acc ^= acc >> 5;
        } else {
            acc ^= 1;
        }

        /* Branch 3: taken ~12.5% (3-bit zero) */
        if ((lfsr & 0x7) == 0) {
            acc ^= (uint64_t)lfsr << 2;
            acc += acc >> 2;
        } else {
            acc += 2;
        }

        /* Branch 4: taken ~25% (2-bit zero) */
        if ((lfsr & 0x3) == 0) {
            acc -= (uint64_t)lfsr >> 1;
            acc ^= acc >> 4;
        } else {
            acc -= 1;
        }
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
