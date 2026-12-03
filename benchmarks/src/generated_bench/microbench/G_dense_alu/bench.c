#include <stdint.h>
#include "common.h"

#define ITERS 256

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t a0 = init, a1 = init+1, a2 = init+2, a3 = init+3;
    uint64_t a4 = init+4, a5 = init+5, a6 = init+6, a7 = init+7;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"

            "addi %0, %0, 1\n\t" "addi %1, %1, 2\n\t"
            "addi %2, %2, 3\n\t" "addi %3, %3, 4\n\t"
            "addi %4, %4, 5\n\t" "addi %5, %5, 6\n\t"
            "addi %6, %6, 7\n\t" "addi %7, %7, 8\n\t"
            : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3),
              "+r"(a4), "+r"(a5), "+r"(a6), "+r"(a7)
        );
    }
    return a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
