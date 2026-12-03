#include <stdint.h>
#include "common.h"

/*
 * Alternating branch direction stress test targeting BPD override
 * bubbles in the BOOM front-end.
 *
 * Each iteration has 4 conditional branches that alternate taken/
 * not-taken based on the iteration parity. The taken paths do
 * different ALU work (add vs xor) so both paths are meaningful.
 *
 * In BOOM, the BTB (F1) stores the last-seen direction for each PC.
 * TAGE (F3) learns the alternating pattern quickly. When BTB predicts
 * the OLD direction and TAGE overrides, a 2-cycle bubble occurs
 * (nBPDOverrideBubbles=2 in gem5 config). With 4 branches per
 * iteration alternating every iteration, ~50% of branches may
 * trigger overrides.
 *
 * The volatile-loaded flag prevents the compiler from hoisting the
 * branch condition out of the loop at -O2.
 */

#define ITERS 4096

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t a0 = init, a1 = init + 1, a2 = init + 2, a3 = init + 3;
    int i;

    for (i = 0; i < ITERS; i++) {
        int odd = i & 1;

        /* Branch 1 */
        if (odd) {
            a0 += a1 + 7;
        } else {
            a0 ^= a1 - 3;
        }

        /* Branch 2 */
        if (odd) {
            a1 += a2 + 13;
        } else {
            a1 ^= a2 - 5;
        }

        /* Branch 3 */
        if (odd) {
            a2 += a3 + 19;
        } else {
            a2 ^= a3 - 9;
        }

        /* Branch 4 */
        if (odd) {
            a3 += a0 + 23;
        } else {
            a3 ^= a0 - 11;
        }
    }
    return a0 + a1 + a2 + a3;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
