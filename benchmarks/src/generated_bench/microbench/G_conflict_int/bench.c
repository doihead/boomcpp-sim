#include <stdint.h>
#include "common.h"

/*
 * Pure-integer L1D conflict miss isolation.
 * Sharpens MC (12.76% mismatch, gem5 too fast) by removing FP confound.
 *
 * 9 sub-arrays of 64 cache lines each (512B each), spaced 4KiB apart so
 * they map to the SAME L1D cache sets. Each iteration reads one cache line
 * from each of 9 arrays — 9 lines competing for 4 ways (BOOM) or 8 ways
 * (gem5). BOOM evicts ~5 per batch; gem5 evicts ~1.
 *
 * BOOM L1D: 16KiB, 4-way, 64 sets, 64B lines, random replacement.
 * gem5 L1D: 32KiB, 8-way, 64 sets, 64B lines, random replacement.
 *
 * Index varies per iteration (LFSR) to spread across 8 cache sets.
 * Array is pre-initialized to prevent dead-code elimination at -O2.
 */

#define NELEM   64
#define NARR     9
#define STRIDE  512   /* uint64_t elements between sub-arrays = 4KiB */
#define ITERS  4096

static uint64_t pool[NARR * STRIDE] __attribute__((aligned(4096)));

#define ARR(a, i) pool[(a) * STRIDE + (i)]

static void init_pool(void) {
    uint32_t lfsr = 0xDEAD;
    int i;
    for (i = 0; i < NARR * STRIDE; i++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        pool[i] = lfsr;
    }
}

__attribute__((noinline))
uint64_t loop(int zero) {
    uint64_t sum = 0;
    uint32_t lfsr = 0xACE1u;
    int iter;

    for (iter = 0; iter < ITERS + zero; iter++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        int idx = lfsr & (NELEM - 1);

        sum += ARR(0, idx);
        sum += ARR(1, idx);
        sum += ARR(2, idx);
        sum += ARR(3, idx);
        sum += ARR(4, idx);
        sum += ARR(5, idx);
        sum += ARR(6, idx);
        sum += ARR(7, idx);
        sum += ARR(8, idx);
    }
    return sum;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    init_pool();

    ROI_BEGIN();
    uint64_t t = loop(argc);
    ROI_END();
    volatile uint64_t a = t;
}
