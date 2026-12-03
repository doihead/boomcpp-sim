#include <stdint.h>
#include "common.h"

#define ITERS 512

static volatile uint64_t data[32];

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    int iter;

    for (iter = 0; iter < ITERS; iter++) {
        uint64_t r0, r1, r2, r3, r4, r5, r6, r7;
        uint64_t r8, r9, r10, r11, r12, r13, r14, r15;

        __asm__ volatile(
            "ld %0, 0(%16)\n\t"
            "ld %1, 8(%16)\n\t"
            "ld %2, 16(%16)\n\t"
            "ld %3, 24(%16)\n\t"
            "ld %4, 32(%16)\n\t"
            "ld %5, 40(%16)\n\t"
            "ld %6, 48(%16)\n\t"
            "ld %7, 56(%16)\n\t"
            "ld %8, 64(%16)\n\t"
            "ld %9, 72(%16)\n\t"
            "ld %10, 80(%16)\n\t"
            "ld %11, 88(%16)\n\t"
            "ld %12, 96(%16)\n\t"
            "ld %13, 104(%16)\n\t"
            "ld %14, 112(%16)\n\t"
            "ld %15, 120(%16)\n\t"
            : "=r"(r0), "=r"(r1), "=r"(r2), "=r"(r3),
              "=r"(r4), "=r"(r5), "=r"(r6), "=r"(r7),
              "=r"(r8), "=r"(r9), "=r"(r10), "=r"(r11),
              "=r"(r12), "=r"(r13), "=r"(r14), "=r"(r15)
            : "r"(data)
            : "memory"
        );

        __asm__ volatile(
            "add %0, %1, %2\n\t"
            "add %0, %0, %3\n\t"
            "add %0, %0, %4\n\t"
            "add %0, %0, %5\n\t"
            "add %0, %0, %6\n\t"
            "add %0, %0, %7\n\t"
            "add %0, %0, %8\n\t"
            "add %0, %0, %9\n\t"
            "add %0, %0, %10\n\t"
            "add %0, %0, %11\n\t"
            "add %0, %0, %12\n\t"
            "add %0, %0, %13\n\t"
            "add %0, %0, %14\n\t"
            "add %0, %0, %15\n\t"
            "add %0, %0, %16\n\t"
            : "+r"(acc)
            : "r"(r0), "r"(r1), "r"(r2), "r"(r3),
              "r"(r4), "r"(r5), "r"(r6), "r"(r7),
              "r"(r8), "r"(r9), "r"(r10), "r"(r11),
              "r"(r12), "r"(r13), "r"(r14), "r"(r15)
        );
    }

    return acc;
}

int main(int argc, char *argv[]) {
    int i;
    for (i = 0; i < 32; i++) data[i] = i * 17 + 3;

    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
