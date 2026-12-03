#include <stdint.h>
#include "common.h"

/*
 * Return prediction isolation via multi-site direct calls.
 *
 * 4 noinline functions (fa-fd), each called from 4 different sites in
 * the loop body.  Each function's ret instruction (jalr x0, ra, 0)
 * returns to a DIFFERENT target on each of its 4 calls, because each
 * call site is at a distinct address.
 *
 * The BTB stores only the LAST target for each ret PC.  With 4 call
 * sites per function accessed in a cyclic pattern, the BTB always has
 * the PREVIOUS call site's return address, not the current one.
 * Result: ~100% return mispredict if the RAS is not used.
 *
 * BOOM's RAS pushes on each jal (call) and pops on ret, correctly
 * predicting all returns regardless of multi-site usage.
 *
 * gem5's RAS may or may not function depending on the indirect
 * predictor configuration.  With indirectBranchPred=NULL, the RAS
 * routing for ret instructions may be broken, causing all returns
 * to mispredict (as observed in G_ras_deep: 100% return mispredict).
 *
 * Different from G_ras_deep (deep recursion → RAS overflow):
 * this benchmark uses FLAT call depth (1) with WIDE fanout.
 * No RAS overflow.  Tests whether the RAS fundamentally works.
 */

#define ITERS 2048

__attribute__((noinline)) uint64_t fa(uint64_t x) { return x + 0x11; }
__attribute__((noinline)) uint64_t fb(uint64_t x) { return x + 0x22; }
__attribute__((noinline)) uint64_t fc(uint64_t x) { return x + 0x33; }
__attribute__((noinline)) uint64_t fd(uint64_t x) { return x + 0x44; }

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t s = init;
    for (int i = 0; i < ITERS; i++) {
        /* Group A: call sites 0-3 */
        s = fa(s);
        s = fb(s);
        s = fc(s);
        s = fd(s);
        /* Group B: call sites 4-7 (same functions, different return addrs) */
        s = fa(s);
        s = fb(s);
        s = fc(s);
        s = fd(s);
        /* Group C: call sites 8-11 */
        s = fa(s);
        s = fb(s);
        s = fc(s);
        s = fd(s);
        /* Group D: call sites 12-15 */
        s = fa(s);
        s = fb(s);
        s = fc(s);
        s = fd(s);
    }
    return s;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
