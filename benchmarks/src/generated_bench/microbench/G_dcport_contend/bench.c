#include <stdint.h>
#include "common.h"

/*
 * D-cache port contention from store burst followed by independent loads.
 *
 * Each iteration: 8 stores to a volatile array, then 4 independent
 * loads from a separate array. All L1D-resident. With memWidth=1,
 * store_commit and load execution share the single dcache port.
 *
 * The 12 memory ops per iteration exactly fill BOOM's 12-entry MEM IQ.
 * BOOM's MEM IQ saturates (mem_iq_full=6,133 cycles on first measurement),
 * causing dispatch stalls. gem5 handles the scheduling with less IQ
 * contention, achieving higher IPC (1.765 vs BOOM's 1.494).
 *
 * Key TMA (RTL): backend_bound=50%, mem_iq_full=6,133, dis_stall=9,269.
 * Zero cache misses, zero branch mispredicts.
 */

#define ITERS 2048

static volatile uint64_t store_arr[16];
static volatile uint64_t load_arr[16];

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t acc = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        uint64_t v = acc + (uint64_t)i;

        /* Burst of 8 stores */
        store_arr[0] = v;
        store_arr[1] = v + 1;
        store_arr[2] = v + 2;
        store_arr[3] = v + 3;
        store_arr[4] = v + 4;
        store_arr[5] = v + 5;
        store_arr[6] = v + 6;
        store_arr[7] = v + 7;

        /* 4 independent loads from different region */
        acc += load_arr[0];
        acc += load_arr[1];
        acc += load_arr[2];
        acc += load_arr[3];
    }
    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    load_arr[0] = 1; load_arr[1] = 2;
    load_arr[2] = 3; load_arr[3] = 4;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
