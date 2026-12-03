#include <stdint.h>
#include "common.h"

/*
 * Taken-branch front-end redirect penalty isolation.
 * Blind spot: CC benchmarks mix prediction accuracy with redirect cost.
 *
 * Each iteration executes 8 unconditional jumps (asm "j") that skip over
 * 4-instruction NOP sleds. The jumps are always taken and perfectly
 * predictable, but each one forces the front-end to redirect the fetch
 * stream. The cycle cost is dominated by front-end redirect bubbles.
 *
 * BOOM (fetchWidth=4 half-words = 2 RV64 insts, decodeWidth=2):
 *   Each taken jump terminates the current fetch packet. The redirect
 *   takes F0→F1→F2→F3 pipeline stages before new instructions arrive.
 *   With decodeWidth=2, only the jump + at most 1 inst can be in a packet.
 *
 * gem5 (fetchWidth=4 insts, decodeWidth=4):
 *   Each taken branch wastes remaining fetch slots. The BPD redirect
 *   pipeline may be shorter/longer than BOOM's.
 *
 * 4096 outer iterations × 8 taken jumps = 32768 taken branches.
 * The NOP sled between labels ensures the jump is truly "taken" (not
 * fall-through) and adds code footprint without being executed.
 */

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t sum = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "j 1f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "1:\n\t"
            "addi %0, %0, 1\n\t"

            "j 2f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "2:\n\t"
            "addi %0, %0, 2\n\t"

            "j 3f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "3:\n\t"
            "addi %0, %0, 3\n\t"

            "j 4f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "4:\n\t"
            "addi %0, %0, 4\n\t"

            "j 5f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "5:\n\t"
            "addi %0, %0, 5\n\t"

            "j 6f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "6:\n\t"
            "addi %0, %0, 6\n\t"

            "j 7f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "7:\n\t"
            "addi %0, %0, 7\n\t"

            "j 8f\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "addi %0, %0, 99\n\t"
            "8:\n\t"
            "addi %0, %0, 8\n\t"
            : "+r"(sum)
            :
            :
        );
    }
    return sum;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
