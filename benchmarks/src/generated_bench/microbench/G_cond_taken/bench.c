#include <stdint.h>
#include "common.h"

/*
 * Dense always-taken conditional branch stress test.
 * Each of 4096 iterations executes 8 "beqz x0, +8" instructions
 * via inline asm, each jumping over 2 NOP instructions. The branches
 * are conditional (beqz) but always taken (x0 is always 0), perfectly
 * predictable. Each taken branch terminates the fetch packet, forcing
 * a front-end redirect. After each branch+nop block, a single addi
 * increments an accumulator.
 *
 * Blind spot: no existing benchmark tests dense always-taken CONDITIONAL
 * branches. G_fetch_taken uses unconditional jumps (j/jal). The BPD
 * pipeline handles conditional branches differently: BTB predicts the
 * target at F1, TAGE confirms direction at F3. For always-taken conditionals,
 * BTB learns the taken target; TAGE agrees. No override bubbles. But the
 * fetch-packet termination and redirect cost may differ from unconditional.
 */

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    register uint64_t acc asm("a0") = init;

    for (int i = 0; i < ITERS; i++) {
        __asm__ volatile(
            /* Branch 1: beqz x0, skip 2 nops */
            "beqz zero, 1f\n\t"
            "nop\n\tnop\n"
            "1: addi %0, %0, 1\n\t"
            /* Branch 2 */
            "beqz zero, 2f\n\t"
            "nop\n\tnop\n"
            "2: addi %0, %0, 2\n\t"
            /* Branch 3 */
            "beqz zero, 3f\n\t"
            "nop\n\tnop\n"
            "3: addi %0, %0, 3\n\t"
            /* Branch 4 */
            "beqz zero, 4f\n\t"
            "nop\n\tnop\n"
            "4: addi %0, %0, 4\n\t"
            /* Branch 5 */
            "beqz zero, 5f\n\t"
            "nop\n\tnop\n"
            "5: addi %0, %0, 5\n\t"
            /* Branch 6 */
            "beqz zero, 6f\n\t"
            "nop\n\tnop\n"
            "6: addi %0, %0, 6\n\t"
            /* Branch 7 */
            "beqz zero, 7f\n\t"
            "nop\n\tnop\n"
            "7: addi %0, %0, 7\n\t"
            /* Branch 8 */
            "beqz zero, 8f\n\t"
            "nop\n\tnop\n"
            "8: addi %0, %0, 8\n\t"
            : "+r"(acc) : : );
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
