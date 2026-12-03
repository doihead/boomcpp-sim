#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    unsigned lfsr = 0xACE1u;
    int i;

    for (i = 0; i < ITERS; i++) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        unsigned b = lfsr;

        uint64_t t = acc;
        if (b & 1)   t += (uint64_t)i;       else t ^= (uint64_t)i;
        if (b & 2)   t -= (uint64_t)(i + 1);  else t += (uint64_t)(i + 1);
        if (b & 4)   t ^= (uint64_t)(i + 2);  else t -= (uint64_t)(i + 2);
        if (b & 8)   t += (uint64_t)(i + 3);  else t ^= (uint64_t)(i + 3);
        if (b & 16)  t -= (uint64_t)(i + 4);  else t += (uint64_t)(i + 4);
        if (b & 32)  t ^= (uint64_t)(i + 5);  else t -= (uint64_t)(i + 5);
        if (b & 64)  t += (uint64_t)(i + 6);  else t ^= (uint64_t)(i + 6);
        if (b & 128) t -= (uint64_t)(i + 7);  else t += (uint64_t)(i + 7);
        acc = t;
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
