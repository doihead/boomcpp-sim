#include <stdint.h>
#include "common.h"

/*
 * Indirect branch (jalr) prediction stress test.
 * Blind spot: no existing benchmark targets indirect branch prediction.
 *
 * 8 minimal noinline functions, dispatched via a function-pointer table
 * indexed by an LFSR. The LFSR produces a pseudo-random sequence of
 * target indices (0-7), making the indirect branch target hard to predict.
 *
 * BOOM predicts indirect branches via the BTB (BoomBTBParams: 128 sets,
 * 2 ways = 256 entries). The BTB stores the last target for each PC;
 * when the target changes, it mispredicts.
 *
 * gem5 uses a dedicated SimpleIndirectPredictor (256 sets, 2 ways,
 * path-history-indexed) that can learn multi-target patterns per PC.
 *
 * 8192 indirect calls with 8 random targets. Each function does minimal
 * work (add + return) so the cycle cost is dominated by the indirect
 * branch prediction penalty, not compute.
 */

#define NTARGETS 8
#define ITERS    8192

__attribute__((noinline)) uint64_t f0(uint64_t x) { return x + 0x11; }
__attribute__((noinline)) uint64_t f1(uint64_t x) { return x + 0x22; }
__attribute__((noinline)) uint64_t f2(uint64_t x) { return x + 0x33; }
__attribute__((noinline)) uint64_t f3(uint64_t x) { return x + 0x44; }
__attribute__((noinline)) uint64_t f4(uint64_t x) { return x + 0x55; }
__attribute__((noinline)) uint64_t f5(uint64_t x) { return x + 0x66; }
__attribute__((noinline)) uint64_t f6(uint64_t x) { return x + 0x77; }
__attribute__((noinline)) uint64_t f7(uint64_t x) { return x + 0x88; }

typedef uint64_t (*func_t)(uint64_t);

static func_t table[NTARGETS] = {f0, f1, f2, f3, f4, f5, f6, f7};

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t sum = init;
    uint32_t lfsr = 0xACE1u;
    int i;

    for (i = 0; i < ITERS; i++) {
        uint32_t bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        int idx = lfsr & (NTARGETS - 1);
        sum = table[idx](sum);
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
