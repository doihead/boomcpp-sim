#include <stdint.h>
#include "common.h"

#define RING_SIZE 256
#define RING_MASK (RING_SIZE - 1)
#define ITERS 8192

static uint64_t ring[RING_SIZE * 8];

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    int i;
    unsigned lfsr = 0xACE1u;
    for (i = 0; i < RING_SIZE; i++) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        ring[i * 8] = lfsr & RING_MASK;
    }

    uint64_t idx = seed & RING_MASK;
    for (i = 0; i < ITERS; i++) {
        uint64_t val, tmp;
        __asm__ volatile(
            "slli %1, %2, 6\n\t"
            "add  %1, %1, %3\n\t"
            "ld   %0, 0(%1)\n\t"
            : "=r"(val), "=&r"(tmp)
            : "r"(idx), "r"((uint64_t)ring)
        );
        uint64_t next;
        __asm__ volatile(
            "xor  %0, %1, %2\n\t"
            "srli %0, %0, 1\n\t"
            "andi %0, %0, 255\n\t"
            : "=r"(next)
            : "r"(val), "r"(idx)
        );
        idx = next;
    }
    return idx;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
