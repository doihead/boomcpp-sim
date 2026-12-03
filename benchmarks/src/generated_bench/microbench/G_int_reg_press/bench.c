#include <stdint.h>
#include "common.h"

#define ITERS 1024

__attribute__((noinline))
uint64_t work(uint64_t seed) {
    uint64_t acc = seed;
    volatile uint64_t div_b = 3;
    uint64_t db = div_b;
    int iter;

    for (iter = 0; iter < ITERS; iter++) {
        uint64_t div_a = acc | 0x4000000000000000ULL;
        uint64_t q;
        __asm__ volatile("divu %0, %1, %2" : "=r"(q) : "r"(div_a), "r"(db));

        uint64_t a0,a1,a2,a3,a4,a5,a6,a7;
        uint64_t a8,a9,a10,a11,a12,a13,a14,a15;

        __asm__ volatile(
            "addi %0, %16, 1\n\t"
            "addi %1, %16, 2\n\t"
            "addi %2, %16, 3\n\t"
            "addi %3, %16, 4\n\t"
            "addi %4, %16, 5\n\t"
            "addi %5, %16, 6\n\t"
            "addi %6, %16, 7\n\t"
            "addi %7, %16, 8\n\t"
            "addi %8, %16, 9\n\t"
            "addi %9, %16, 10\n\t"
            "addi %10,%16, 11\n\t"
            "addi %11,%16, 12\n\t"
            "addi %12,%16, 13\n\t"
            "addi %13,%16, 14\n\t"
            "addi %14,%16, 15\n\t"
            "addi %15,%16, 16\n\t"
            : "=r"(a0), "=r"(a1), "=r"(a2), "=r"(a3),
              "=r"(a4), "=r"(a5), "=r"(a6), "=r"(a7),
              "=r"(a8), "=r"(a9), "=r"(a10),"=r"(a11),
              "=r"(a12),"=r"(a13),"=r"(a14),"=r"(a15)
            : "r"(acc)
        );

        uint64_t b0,b1,b2,b3,b4,b5,b6,b7;
        uint64_t b8,b9,b10,b11,b12,b13,b14,b15;

        __asm__ volatile(
            "xori %0, %16, 17\n\t"
            "xori %1, %16, 18\n\t"
            "xori %2, %16, 19\n\t"
            "xori %3, %16, 20\n\t"
            "xori %4, %16, 21\n\t"
            "xori %5, %16, 22\n\t"
            "xori %6, %16, 23\n\t"
            "xori %7, %16, 24\n\t"
            "xori %8, %16, 25\n\t"
            "xori %9, %16, 26\n\t"
            "xori %10,%16, 27\n\t"
            "xori %11,%16, 28\n\t"
            "xori %12,%16, 29\n\t"
            "xori %13,%16, 30\n\t"
            "xori %14,%16, 31\n\t"
            "xori %15,%16, 32\n\t"
            : "=r"(b0), "=r"(b1), "=r"(b2), "=r"(b3),
              "=r"(b4), "=r"(b5), "=r"(b6), "=r"(b7),
              "=r"(b8), "=r"(b9), "=r"(b10),"=r"(b11),
              "=r"(b12),"=r"(b13),"=r"(b14),"=r"(b15)
            : "r"(q)
        );

        uint64_t sum_a = a0+a1+a2+a3+a4+a5+a6+a7
                       + a8+a9+a10+a11+a12+a13+a14+a15;
        uint64_t sum_b = b0+b1+b2+b3+b4+b5+b6+b7
                       + b8+b9+b10+b11+b12+b13+b14+b15;

        acc = acc ^ (sum_a + sum_b + q);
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
