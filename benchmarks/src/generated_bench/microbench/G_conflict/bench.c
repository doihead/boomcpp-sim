#include <stdint.h>
#include "common.h"

/* 5-way L1D set conflict with store+load (dirty evictions).
 * 5 addresses map to the same L1D set (stride=4096, 64 sets x 64B).
 * 4-way cache -> conflict misses after warmup.
 * Store+load pattern causes dirty writebacks on eviction.
 * Targets store-to-load forwarding + dirty WB cost gap.
 */

#define NWAY   5
#define STRIDE 4096
#define ITERS  1024

static volatile int arena[NWAY * (STRIDE / sizeof(int))]
    __attribute__((aligned(4096)));

__attribute__((noinline))
int loop(int init) {
    int t = init;
    for (int i = 0; i < ITERS; i++) {
        arena[0 * (STRIDE/4)] += t;
        t += arena[0 * (STRIDE/4)];
        arena[1 * (STRIDE/4)] += t;
        t += arena[1 * (STRIDE/4)];
        arena[2 * (STRIDE/4)] += t;
        t += arena[2 * (STRIDE/4)];
        arena[3 * (STRIDE/4)] += t;
        t += arena[3 * (STRIDE/4)];
        arena[4 * (STRIDE/4)] += t;
        t += arena[4 * (STRIDE/4)];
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
