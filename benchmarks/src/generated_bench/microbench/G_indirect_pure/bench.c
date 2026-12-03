#include <stdint.h>
#include "common.h"

#define NTARGETS 8
#define ITERS    8192

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    uint32_t lfsr = 0xACE1u;
    int i;

    static void *targets[] = {&&t0, &&t1, &&t2, &&t3, &&t4, &&t5, &&t6, &&t7};

    for (i = 0; i < ITERS; i++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        int idx = lfsr & (NTARGETS - 1);

        goto *targets[idx];
    t0: acc += 0x11; goto cont;
    t1: acc += 0x22; goto cont;
    t2: acc += 0x33; goto cont;
    t3: acc += 0x44; goto cont;
    t4: acc += 0x55; goto cont;
    t5: acc += 0x66; goto cont;
    t6: acc += 0x77; goto cont;
    t7: acc += 0x88; goto cont;
    cont: ;
    }

    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
    (void)r;
}
