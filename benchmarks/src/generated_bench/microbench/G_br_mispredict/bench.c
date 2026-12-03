#include <stdint.h>
#include "common.h"

#define ITERS 8192

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t acc = init;
    uint64_t lfsr = 0xD5A3B907u;
    int i;

    for (i = 0; i < ITERS; i++) {
        lfsr ^= lfsr << 13;
        lfsr ^= lfsr >> 7;
        lfsr ^= lfsr << 17;

        if (lfsr & (1u << 16)) {
            acc += (lfsr >> 3);
        } else {
            acc ^= (lfsr >> 5);
        }

        lfsr ^= lfsr << 13;
        lfsr ^= lfsr >> 7;
        lfsr ^= lfsr << 17;

        if (lfsr & (1u << 16)) {
            acc += (lfsr >> 7);
        } else {
            acc ^= (lfsr >> 2);
        }
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
