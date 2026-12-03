#include <stdint.h>
#include "common.h"

/*
 * Branch mask capacity benchmark.
 * BOOM MediumBoom: maxBrCount=12 (12-bit branch mask).
 * gem5 O3CPU: no branch mask limit.
 *
 * Each iteration: 3 dependent multiplies (18 cycles to produce x),
 * then 20 conditional branches that depend on x. The branches dispatch
 * before x is ready, filling the 12-entry branch mask and stalling
 * dispatch. gem5 dispatches all branches freely.
 */

#define ITERS 2048

__attribute__((noinline))
uint64_t loop(uint64_t seed, uint64_t k) {
    uint64_t x = seed;
    uint64_t sum = 0;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile("mul %0, %0, %1" : "+r"(x) : "r"(k));
        __asm__ volatile("mul %0, %0, %1" : "+r"(x) : "r"(k));
        __asm__ volatile("mul %0, %0, %1" : "+r"(x) : "r"(k));

        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
        __asm__ volatile("beqz %1, 1f; addi %0, %0, 1; 1:" : "+r"(sum) : "r"(x));
    }
    return sum + x;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    volatile uint64_t vk = 3;
    uint64_t k = vk + (uint64_t)argc;
    uint64_t seed = k + 7;

    ROI_BEGIN();
    uint64_t t = loop(seed, k);
    ROI_END();
    volatile uint64_t r = t;
}
