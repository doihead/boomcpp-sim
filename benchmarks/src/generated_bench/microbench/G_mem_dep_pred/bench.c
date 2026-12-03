#include <stdint.h>
#include "common.h"

#define ITERS 4096
#define NSLOTS 8

static volatile uint64_t slots[NSLOTS];

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    uint32_t lfsr = 0xACE1u;
    int i;

    for (i = 0; i < NSLOTS; i++)
        slots[i] = i + 100;

    for (i = 0; i < ITERS; i++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);

        int st_idx = lfsr & (NSLOTS - 1);
        int ld_idx = (lfsr >> 3) & (NSLOTS - 1);

        uint64_t st_val;
        __asm__ volatile(
            "add %0, %1, %2\n\t"
            : "=r"(st_val)
            : "r"(acc), "r"((uint64_t)i)
        );

        uint64_t st_addr = (uint64_t)&slots[st_idx];
        uint64_t ld_addr = (uint64_t)&slots[ld_idx];

        __asm__ volatile(
            "sd %0, 0(%1)\n\t"
            : : "r"(st_val), "r"(st_addr)
            : "memory"
        );

        uint64_t loaded;
        __asm__ volatile(
            "ld %0, 0(%1)\n\t"
            : "=r"(loaded)
            : "r"(ld_addr)
            : "memory"
        );

        acc = loaded + (acc >> 1);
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
