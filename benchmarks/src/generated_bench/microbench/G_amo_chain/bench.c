#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t *slot, uint64_t seed) {
    uint64_t val = seed | 1;
    int i;

    for (i = 0; i < ITERS; i++) {
        uint64_t old;
        __asm__ volatile(
            "amoadd.d %0, %1, (%2)"
            : "=r"(old)
            : "r"(val), "r"(slot)
            : "memory"
        );
        val = old + 1;
    }
    return val;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    static uint64_t shared_slot;
    shared_slot = (uint64_t)argc;
    ROI_BEGIN();
    uint64_t t = loop(&shared_slot, (uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
