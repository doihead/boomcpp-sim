#include <stdint.h>
#include "common.h"

/*
 * Sharpen CCm (10.56% residual, gem5 too slow).
 * CCm conflates heavily-biased branches with integer multiply (5*t, 3*t).
 * This strips out multiply: pure ALU (add/sub/xor) with the same
 * biased-branch pattern (1-in-256 taken).  If the gap persists,
 * the root cause is branch handling, not multiply interaction.
 *
 * 256 iterations inner * 32 outer = 8192 total.
 * Each iteration: 1 conditional branch (taken 1/256), 1 loop branch.
 * Taken path: 3 ALU ops.  Not-taken path: 2 ALU ops.
 */

#define INNER 256
#define OUTER 32

__attribute__((noinline))
int loop(int zero) {
    int t = 0;
    int iter, i;
    for (iter = 0; iter < OUTER; ++iter) {
        for (i = 0; i < INNER; i += 1) {
            if (i == zero + 2) {
                t = t + 3 + (t ^ 7);
            } else {
                t = t - 1 + (t ^ 5);
            }
        }
    }
    return t;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    int t = loop(argc);
    ROI_END();
    volatile int a = t;
}
