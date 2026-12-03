#include <stdint.h>
#include "common.h"

#define ITERS 2048

__attribute__((noinline))
uint64_t loop(uint64_t seed) {
    volatile uint64_t slot;
    uint64_t val = seed | 1;
    int i;

    for (i = 0; i < ITERS; i++) {
        slot = val;
        __asm__ volatile("fence rw, rw" ::: "memory");
        val = slot;
        val = val + 1;

        slot = val;
        __asm__ volatile("fence rw, rw" ::: "memory");
        val = slot;
        val = val + 1;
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
