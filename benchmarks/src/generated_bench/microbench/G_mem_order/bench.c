#include <stdint.h>
#include "common.h"

#define ITERS 4096

static volatile uint64_t slot;

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed + 1;
    volatile uint64_t vmul = 7;
    uint64_t m = vmul;
    int iter;

    slot = 42;

    for (iter = 0; iter < ITERS; iter++) {
        uint64_t zero_but_late;

        __asm__ volatile(
            "mul  %0, %1, %2\n\t"
            "mul  %0, %0, %2\n\t"
            "mul  %0, %0, %2\n\t"
            "sub  %0, %0, %0\n\t"
            : "=r"(zero_but_late)
            : "r"(acc), "r"(m)
        );

        uint64_t store_addr;
        __asm__ volatile(
            "add %0, %1, %2\n\t"
            : "=r"(store_addr)
            : "r"((uint64_t)&slot), "r"(zero_but_late)
        );

        uint64_t store_val = acc + iter;
        __asm__ volatile(
            "sd %0, 0(%1)\n\t"
            :
            : "r"(store_val), "r"(store_addr)
            : "memory"
        );

        uint64_t loaded;
        __asm__ volatile(
            "ld %0, 0(%1)\n\t"
            : "=r"(loaded)
            : "r"(&slot)
            : "memory"
        );

        acc = loaded ^ (acc + 1);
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
