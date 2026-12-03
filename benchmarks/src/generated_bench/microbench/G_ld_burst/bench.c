#include <stdint.h>
#include "common.h"

/*
 * Load burst at MEM IQ capacity boundary.
 *
 * Each iteration performs 12 independent loads from L1D-resident
 * volatile slots, accumulated via a serial add chain. The 12 loads
 * exactly fill the 12-entry MEM IQ, creating scheduling pressure at
 * the capacity boundary — the same mechanism as G_dcport_contend but
 * with pure loads (no store-commit port contention).
 *
 * The serial add chain (t += slot[k]) prevents the compiler from
 * reordering or optimizing away loads, while creating a data
 * dependency that limits add throughput to 1/cycle.
 */

#define ITERS 2048

static volatile uint64_t slot[16];

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    uint64_t t = init;
    int i;
    for (i = 0; i < ITERS; i++) {
        t += slot[0];  t += slot[1];  t += slot[2];  t += slot[3];
        t += slot[4];  t += slot[5];  t += slot[6];  t += slot[7];
        t += slot[8];  t += slot[9];  t += slot[10]; t += slot[11];
    }
    return t;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    int j;
    for (j = 0; j < 12; j++) slot[j] = j + 1;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
