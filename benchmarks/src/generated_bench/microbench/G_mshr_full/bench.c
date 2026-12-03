#include <stdint.h>
#include "common.h"

/*
 * MSHR contention from concurrent L1D misses hitting L2.
 * Blind spot: no existing benchmark isolates MSHR-full stalls.
 *
 * 6 independent LFSR-driven index streams access a 64KiB array (exceeds
 * both 16KiB BOOM L1D and 32KiB gem5 L1D, fits in 512KiB L2). Each
 * iteration loads from 6 random cache lines — all likely L1D misses.
 * The 6 loads are independent (no data dependency between them), so the
 * pipeline can issue them concurrently if MSHRs are available.
 *
 * BOOM MediumBoom: nMSHRs=2. Only 2 of 6 misses can be outstanding;
 *   the remaining 4 stall until an MSHR frees up (load_nack_retries).
 * gem5: mshrs=8. All 6 misses can be outstanding simultaneously,
 *   achieving much higher memory-level parallelism (MLP).
 *
 * 4096 iterations × 6 loads = 24576 loads. The sums are accumulated
 * independently per stream to avoid inter-stream data dependencies.
 * Array is pre-initialized to prevent dead-code elimination at -O2.
 */

#define ASIZE   (64 * 1024 / 8)   /* 64KiB = 8192 uint64_t elements */
#define AMASK   (ASIZE - 1)
#define ITERS   4096

static uint64_t arr[ASIZE] __attribute__((aligned(4096)));

static void init_arr(void) {
    uint32_t lfsr = 0xFACE;
    int i;
    for (i = 0; i < ASIZE; i++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        arr[i] = lfsr;
    }
}

__attribute__((noinline))
uint64_t loop(int zero) {
    uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0;
    uint32_t lf0 = 0xACE1, lf1 = 0xBEEF, lf2 = 0xCAFE;
    uint32_t lf3 = 0xDEAD, lf4 = 0xFACE, lf5 = 0x1234;
    int i;

    for (i = 0; i < ITERS + zero; i++) {
        uint32_t bit;
        #define STEP_LFSR(lf) do { \
            bit = ((lf >> 0) ^ (lf >> 2) ^ (lf >> 3) ^ (lf >> 5)) & 1; \
            lf = (lf >> 1) | (bit << 15); \
        } while(0)

        STEP_LFSR(lf0); s0 += arr[lf0 & AMASK];
        STEP_LFSR(lf1); s1 += arr[lf1 & AMASK];
        STEP_LFSR(lf2); s2 += arr[lf2 & AMASK];
        STEP_LFSR(lf3); s3 += arr[lf3 & AMASK];
        STEP_LFSR(lf4); s4 += arr[lf4 & AMASK];
        STEP_LFSR(lf5); s5 += arr[lf5 & AMASK];
    }
    return s0 + s1 + s2 + s3 + s4 + s5;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    init_arr();

    ROI_BEGIN();
    uint64_t t = loop(argc);
    ROI_END();
    volatile uint64_t a = t;
}
