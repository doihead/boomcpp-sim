#include <stdint.h>
#include "common.h"

#define ITERS 2048
#define ARR_SIZE 128
#define ARR_MASK (ARR_SIZE - 1)

static uint64_t arr[ARR_SIZE];

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    volatile uint64_t vmul = 0x9E3779B97F4A7C15ULL;
    uint64_t m = vmul;
    int i;

    for (i = 0; i < ARR_SIZE; i++)
        arr[i] = (uint64_t)i;

    for (i = 0; i < ITERS; i++) {
        uint64_t idx;
        __asm__ volatile(
            "mul %0, %1, %2\n\t"
            "mul %0, %0, %2\n\t"
            : "=r"(idx) : "r"(seed), "r"(m)
        );
        idx = (idx >> 3) & ARR_MASK;

        uint64_t base;
        __asm__ volatile(
            "slli %0, %1, 3\n\t"
            "add  %0, %0, %2\n\t"
            : "=r"(base)
            : "r"(idx), "r"((uint64_t)arr)
        );

        uint64_t v0,v1,v2,v3,v4,v5,v6,v7,v8,v9,v10,v11;
        __asm__ volatile(
            "ld %0,  0(%12)\n\t"
            "ld %1,  8(%12)\n\t"
            "ld %2, 16(%12)\n\t"
            "ld %3, 24(%12)\n\t"
            "ld %4, 32(%12)\n\t"
            "ld %5, 40(%12)\n\t"
            "ld %6, 48(%12)\n\t"
            "ld %7, 56(%12)\n\t"
            "ld %8, 64(%12)\n\t"
            "ld %9, 72(%12)\n\t"
            "ld %10,80(%12)\n\t"
            "ld %11,88(%12)\n\t"
            : "=r"(v0),"=r"(v1),"=r"(v2),"=r"(v3),
              "=r"(v4),"=r"(v5),"=r"(v6),"=r"(v7),
              "=r"(v8),"=r"(v9),"=r"(v10),"=r"(v11)
            : "r"(base)
        );

        seed = v0 ^ v1 ^ v2 ^ v3 ^ v4 ^ v5 ^ v6 ^ v7
             ^ v8 ^ v9 ^ v10 ^ v11;
    }
    return seed;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
