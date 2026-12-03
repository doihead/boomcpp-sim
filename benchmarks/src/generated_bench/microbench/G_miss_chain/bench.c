#include <stdint.h>
#include "common.h"

#define NODES 512
#define NODE_MASK (NODES - 1)
#define CHASE_ITERS 32
#define NODE_STRIDE 8

static uint64_t ring[NODES * NODE_STRIDE];

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    int i, pass;
    unsigned lfsr = 0xACE1u;
    uint64_t perm[NODES];

    for (i = 0; i < NODES; i++) perm[i] = i;
    for (i = NODES - 1; i > 0; i--) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        unsigned j = lfsr % (unsigned)(i + 1);
        uint64_t tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
    }
    for (i = 0; i < NODES; i++)
        ring[perm[i] * NODE_STRIDE] = perm[(i + 1) % NODES];

    uint64_t idx = 0;
    uint64_t acc = seed;

    for (pass = 0; pass < CHASE_ITERS; pass++) {
        for (i = 0; i < NODES; i++) {
            uint64_t val, tmp;
            __asm__ volatile(
                "slli %1, %2, 6\n\t"
                "add  %1, %1, %3\n\t"
                "ld   %0, 0(%1)\n\t"
                : "=r"(val), "=&r"(tmp)
                : "r"(idx), "r"((uint64_t)ring)
            );
            __asm__ volatile(
                "add %0, %0, %1\n\t"
                : "+r"(acc) : "r"(val)
            );
            idx = val;
        }
    }
    return acc ^ idx;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
