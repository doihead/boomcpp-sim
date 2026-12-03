#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t a = init;
    for (int i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "addi %0, %0, 1\n\t"
            "beqz zero, 1f\n\t"
            "nop\n\t"
            "1: addi %0, %0, 2\n\t"
            "beqz zero, 2f\n\t"
            "nop\n\t"
            "2: addi %0, %0, 3\n\t"
            "beqz zero, 3f\n\t"
            "nop\n\t"
            "3: addi %0, %0, 4\n\t"
            "beqz zero, 4f\n\t"
            "nop\n\t"
            "4: addi %0, %0, 5\n\t"
            "beqz zero, 5f\n\t"
            "nop\n\t"
            "5: addi %0, %0, 6\n\t"
            "beqz zero, 6f\n\t"
            "nop\n\t"
            "6: addi %0, %0, 7\n\t"
            "beqz zero, 7f\n\t"
            "nop\n\t"
            "7: addi %0, %0, 8\n\t"
            "beqz zero, 8f\n\t"
            "nop\n\t"
            "8:\n\t"
            : "+r"(a) : :
        );
    }
    return a;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
