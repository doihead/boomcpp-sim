#include <stdint.h>
#include "common.h"

/*
 * Sequential stride load benchmark stressing L1D capacity + prefetcher.
 * Array of 3072 uint64_t = 24KiB: fits in gem5's 32KiB L1D but NOT in
 * BOOM's 16KiB L1D. Eight independent accumulator chains give high MLP.
 * On repeated passes, gem5 hits L1D; BOOM misses ~128 cache lines per pass
 * and relies on NLPrefetcher + 2 MSHRs to partially mask latency.
 */

#define ASIZE 3072
#define PASSES 8

int64_t arr[ASIZE];

__attribute__((noinline))
int64_t loop(int zero) {
    int64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    int64_t s4 = 0, s5 = 0, s6 = 0, s7 = 0;
    int i, pass;

    for (pass = 0; pass < PASSES; pass++) {
        for (i = zero; i < ASIZE; i += 8) {
            s0 += arr[i + 0];
            s1 += arr[i + 1];
            s2 += arr[i + 2];
            s3 += arr[i + 3];
            s4 += arr[i + 4];
            s5 += arr[i + 5];
            s6 += arr[i + 6];
            s7 += arr[i + 7];
        }
    }
    return s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    int i;
    for (i = 0; i < ASIZE; i++)
        arr[i] = (int64_t)(i * 3 + 1);

    ROI_BEGIN();
    int64_t t = loop(argc);
    ROI_END();
    volatile int64_t r = t;
}
