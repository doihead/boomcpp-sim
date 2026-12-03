#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t *slot, uint64_t seed) {
    uint64_t val = seed | 1;
    int i;

    for (i = 0; i < ITERS; i++) {
        uint64_t old;
        uint64_t sc_result;
        __asm__ volatile(
            "1:\n"
            "  lr.d %0, (%2)\n"
            "  add  %0, %0, %3\n"
            "  sc.d %1, %0, (%2)\n"
            "  bnez %1, 1b\n"
            : "=&r"(old), "=&r"(sc_result)
            : "r"(slot), "r"(val)
            : "memory"
        );
        val = old;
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
