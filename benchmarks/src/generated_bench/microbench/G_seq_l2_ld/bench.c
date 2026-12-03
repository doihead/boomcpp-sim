#include <stdint.h>
#include "common.h"

#define NLINES 384
#define REPS   32

static uint64_t arr[NLINES * 8] __attribute__((aligned(64)));

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t sum0 = init, sum1 = init + 1;
    uint64_t sum2 = init + 2, sum3 = init + 3;
    int rep, i;

    for (rep = 0; rep < REPS; rep++) {
        for (i = 0; i < NLINES; i += 4) {
            sum0 += arr[(i + 0) * 8];
            sum1 += arr[(i + 1) * 8];
            sum2 += arr[(i + 2) * 8];
            sum3 += arr[(i + 3) * 8];
        }
    }
    return sum0 + sum1 + sum2 + sum3;
}

int main(int argc, char *argv[]) {
    int i;
    uint64_t lfsr = 0xACE1u;
    for (i = 0; i < NLINES * 8; i++) {
        lfsr ^= lfsr << 13;
        lfsr ^= lfsr >> 7;
        lfsr ^= lfsr << 17;
        arr[i] = lfsr;
    }

    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
